// The output guard's level limit (output_guard.h) and the outputLimit() hook in the CLAP wrapper
// (clap_wrapper.h): a DSP that declares `float outputLimit() const` has a finite block beyond it
// leave as silence. Cases ported from the earlier engine's output_safety_test, plus the wrapper path. A tiny
// plugin built from <gsdf/plugin.h> and <gsdf/clap_wrapper.h> (no entry point). Plain main, exit
// 0 = pass. Run by tests/test_sdk.sh, which also compiles output_limit_nohook_test.cpp: this file
// again with the hook left out.
#include <cmath>
#include <cstdio>
#include <limits>
#include <vector>

#define GSDF_NUM_PARAMS 1
#include <gsdf/dsp.h>
#include <gsdf/output_guard.h>

struct GsdfDsp {
  void prepare(const gsdf::ProcessSpec&) {}
  template <typename Sample>
  void process(gsdf::AudioBlock<Sample>& io, const float*) {
    // Every sample is a blow-up: 1e6 is +120 dBFS.
    for (size_t c = 0; c < io.getNumChannels(); ++c)
      for (size_t i = 0; i < io.getNumSamples(); ++i) io.getChannelPointer(c)[i] = (Sample) 1.0e6;
  }
#ifndef GSDF_TEST_NO_OUTPUT_LIMIT
  float outputLimit() const { return 1000.0f; }
#endif
};

#include <gsdf/plugin.h>

static const gsdf::ParamInfo kParamTable[GSDF_NUM_PARAMS] = {
    {"gain", "Gain", "dB", -60.0f, 12.0f, 0.0f, 0},
};
static const gsdf::PluginDescriptor kDesc = {
    "dev.gsdf.test.limit", "Limit Test", "Limit Vendor", "1.0.0", "", "", false, kParamTable, GSDF_NUM_PARAMS,
};

#include <gsdf/clap_wrapper.h>

using namespace gsdf;

static int g_failed = 0;
static void check(bool ok, const char* what) {
  std::printf("%s %s\n", ok ? "  ok  " : "  FAIL", what);
  if (!ok) ++g_failed;
}

struct Block {
  std::vector<float> l, r;
  float* ptr[2];
  explicit Block(float v) : l(64, 0.25f), r(64, 0.25f) { l[10] = v; ptr[0] = l.data(); ptr[1] = r.data(); }
  bool allZero() const {
    for (float x : l) if (x != 0.0f) return false;
    for (float x : r) if (x != 0.0f) return false;
    return true;
  }
};

#ifndef GSDF_TEST_NO_OUTPUT_LIMIT
// OutputGuard-level cases (identical whatever the DSP declares).
static void guardCases() {
  const float nan = std::numeric_limits<float>::quiet_NaN();
  const float inf = std::numeric_limits<float>::infinity();
  for (float v : {nan, inf, -inf}) {
    Block b(v);
    detail::OutputGuard g;
    const bool first = g.check<float>(b.ptr, 2, nullptr, 0, 64, 1000.0f);
    check(first && b.allZero() && g.trips == 1 && g.limitTrips == 0, "NaN/Inf/-Inf: silenced, counted in trips only");
  }
  {
    Block b(1.0e6f);
    detail::OutputGuard g;
    const bool first = g.check<float>(b.ptr, 2, nullptr, 0, 64, 1000.0f);
    check(!first && b.allZero() && g.trips == 0 && g.limitTrips == 1, "a finite blow-up is silenced, counted in limitTrips only");
    detail::OutputGuard other;
    check(other.trips == 0 && other.limitTrips == 0, "the counts belong to one guard");
    detail::OutputGuard copy(g);
    check(copy.limitTrips == 1, "a copy carries limitTrips");
  }
  {
    Block b(-1.0e6f);
    detail::OutputGuard g;
    g.check<float>(b.ptr, 2, nullptr, 0, 64, 1000.0f);
    check(b.allZero() && g.limitTrips == 1, "a large negative sample counts too");
  }
  {
    Block b(900.0f);
    detail::OutputGuard g;
    check(!g.check<float>(b.ptr, 2, nullptr, 0, 64, 1000.0f) && b.l[10] == 900.0f && g.limitTrips == 0, "900 against 1000 passes untouched");
  }
  {
    Block b(900.0f);
    detail::OutputGuard g;
    g.check<float>(b.ptr, 2, nullptr, 0, 64, 900.0f);
    check(b.l[10] == 900.0f && g.limitTrips == 0, "exactly at the limit passes (not >=)");
  }
  {
    Block b(1.0e6f);
    detail::OutputGuard g;
    check(!g.check<float>(b.ptr, 2, nullptr, 0, 64) && b.l[10] == 1.0e6f && g.limitTrips == 0, "limit 0 (off) leaves 1e6 untouched");
  }
  {
    double d[8] = {0, 0, 0, 1.0e6, 0, 0, 0, 0};
    check(!detail::samplesWithin(d, 8, 1000.0f) && detail::samplesWithin(d, 3, 1000.0f), "samplesWithin works on doubles");
  }
}
#endif

// Through the wrapper's process entry.
static void wrapperCase() {
  const clap_plugin_t* plugin = clapwrap::factoryCreate(nullptr, nullptr, kDesc.id);
  clapwrap::pluginInit(plugin);
  clapwrap::pluginActivate(plugin, 48000.0, 1, 64);
  std::vector<float> inL(64, 0.0f), inR(64, 0.0f), outL(64, 0.25f), outR(64, 0.25f);
  float* inCh[2] = {inL.data(), inR.data()};
  float* outCh[2] = {outL.data(), outR.data()};
  clap_audio_buffer_t in{}, out{};
  in.channel_count = 2; in.data32 = inCh;
  out.channel_count = 2; out.data32 = outCh;
  clap_process_t p{};
  p.frames_count = 64;
  p.audio_inputs = &in; p.audio_inputs_count = 1;
  p.audio_outputs = &out; p.audio_outputs_count = 1;
  clapwrap::pluginStartProcessing(plugin);
  clapwrap::pluginProcess(plugin, &p);
  bool zero = true, blown = true;
  for (int i = 0; i < 64; ++i) {
    zero = zero && outL[i] == 0.0f && outR[i] == 0.0f;
    blown = blown && outL[i] == 1.0e6f && outR[i] == 1.0e6f;
  }
#ifndef GSDF_TEST_NO_OUTPUT_LIMIT
  check(zero, "a DSP declaring outputLimit() 1000 that outputs 1e6 comes out all zeros through the wrapper");
  check(clapwrap::self(plugin)->outputGuard.limitTrips == 1 && clapwrap::self(plugin)->outputGuard.trips == 0,
        "the wrapper counted it in limitTrips");
#else
  check(blown, "the same DSP without the hook comes out 1e6 through the wrapper");
  check(clapwrap::self(plugin)->outputGuard.limitTrips == 0, "and nothing is counted");
#endif
  clapwrap::pluginDestroy(plugin);
}

int main() {
#ifndef GSDF_TEST_NO_OUTPUT_LIMIT
  guardCases();
#endif
  wrapperCase();
  std::printf("output_limit: %s\n", g_failed ? "FAIL" : "ok");
  return g_failed ? 1 : 0;
}
