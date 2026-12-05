// Output safety through the real CLAP wrapper: NaN, Inf and a blow-up leave as silence, the plugin
// recovers on the next clean block, and denormal input comes out flushed (REQ-06).
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <vector>

#include <gsdf/testing/clap_test_host.h>
#include "../thresholds_read.h"

using gsdf::testing::ClapTestHost;
using gsdf::testing::ParamEvent;

namespace {
int g_fail = 0;
void report(bool ok, double rate, const char* what) {
  std::printf("  %-4s %6.0f Hz  %s\n", ok ? "ok" : "FAIL", rate, what);
  if (!ok) ++g_fail;
}
constexpr uint32_t kBlock = 256;  // a typical host block; the matrix covers 1/37/8192
}  // namespace

int main(int argc, char** argv) {
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  if (argc < 2) { std::fprintf(stderr, "usage: sanitize thresholds.json\n"); return 2; }
  const gsdf::JsonValue th = gsdftest::loadThresholds(argv[1]);
  const double toneHz = gsdftest::threshold(th, "tone_hz");
  const double kPi = std::acos(-1.0);

  for (double rate : gsdftest::thresholdList(th, "rates_hz")) {
    ClapTestHost host;
    if (!host.open() || !host.activate(rate, 1, kBlock) || !host.startProcessing()) {
      std::printf("FAIL cannot open the plugin\n");
      return 1;
    }
    std::vector<float> inL(kBlock), inR(kBlock), outL(kBlock), outR(kBlock);
    float* in[2] = {inL.data(), inR.data()};
    float* out[2] = {outL.data(), outR.data()};
    double phase = 0.0;
    auto fillSine = [&] {  // -18 dBFS peak, EBU R68 line-up (thresholds levels_dbfs[1])
      const double amp = std::pow(10.0, gsdftest::thresholdList(th, "levels_dbfs")[1] / 20.0);
      for (uint32_t i = 0; i < kBlock; ++i) {
        inL[i] = inR[i] = (float)(amp * std::sin(phase));
        phase += 2.0 * kPi * toneHz / rate;
      }
    };
    auto run = [&](const ParamEvent* ev, uint32_t n) { return host.process(in, out, 2, kBlock, ev, n); };
    auto allZero = [&] {
      for (uint32_t i = 0; i < kBlock; ++i) if (outL[i] != 0.0f || outR[i] != 0.0f) return false;
      return true;
    };
    auto finiteNonSilent = [&] {
      bool nz = false;
      for (uint32_t i = 0; i < kBlock; ++i) {
        if (!std::isfinite(outL[i]) || !std::isfinite(outR[i])) return false;
        if (outL[i] != 0.0f) nz = true;
      }
      return nz;
    };

    const ParamEvent gain0{0, 0, 0.0};
    fillSine();
    run(&gain0, 1);
    fillSine();
    run(nullptr, 0);
    report(finiteNonSilent(), rate, "clean sine: finite and not silent");

    const float bads[] = {std::numeric_limits<float>::quiet_NaN(),
                          std::numeric_limits<float>::infinity(),
                          -std::numeric_limits<float>::infinity(), 1.0e6f /* +120 dBFS */};
    const char* names[] = {"NaN in channel 0: both channels exactly 0", "+Inf: both channels exactly 0",
                           "-Inf: both channels exactly 0", "1e6 (+120 dBFS) blow-up: all 0"};
    for (int k = 0; k < 4; ++k) {
      fillSine();
      inL[kBlock / 2] = bads[k];
      run(nullptr, 0);
      report(allZero(), rate, names[k]);
      fillSine();
      run(nullptr, 0);
      report(finiteNonSilent(), rate, "recovers: next clean block is not silent");
    }

    // 900 = +59.1 dBFS, under the +60 dBFS limit: passes unchanged (gain is 0 dB).
    std::fill(inL.begin(), inL.end(), 900.0f);
    std::fill(inR.begin(), inR.end(), 900.0f);
    run(nullptr, 0);
    bool same = true;
    const double eps = gsdftest::threshold(th, "float_rel_eps");
    // The plugin delays everything by the latency it reports (a host compensates for it), so the first
    // `latency` samples of this block are still the sine before it; judge the constant from there.
    const uint32_t lat = host.latency();
    if (lat >= kBlock) same = false;
    for (uint32_t i = lat; i < kBlock; ++i)
      if (std::fabs(outL[i] - 900.0f) > 900.0 * eps || std::fabs(outR[i] - 900.0f) > 900.0 * eps) same = false;
    report(same, rate, "900.0 (+59.1 dBFS, under the limit) passes unchanged");
    fillSine();
    run(nullptr, 0);
    report(finiteNonSilent(), rate, "recovers after the loud block");

    // Denormals: gain -6 dB, input 1e-40f (subnormal: below FLT_MIN 1.18e-38). Unflushed, the
    // product stays subnormal.
    const ParamEvent gainM6{0, 0, -6.0};
    std::fill(inL.begin(), inL.end(), 1e-40f);
    std::fill(inR.begin(), inR.end(), 1e-40f);
    run(&gainM6, 1);
    bool anySub = false;
    for (uint32_t i = 0; i < kBlock; ++i)
      if (std::fpclassify(outL[i]) == FP_SUBNORMAL || std::fpclassify(outR[i]) == FP_SUBNORMAL) anySub = true;
    report(!anySub, rate, "subnormal input: no subnormal sample in the output");

    host.stopProcessing();
    host.close();
  }
  std::printf("%s\n", g_fail ? "SANITIZE FAILED" : "SANITIZE PASSED");
  return g_fail ? 1 : 0;
}
