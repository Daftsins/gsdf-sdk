// Behaviour of gsdf::Gain as a fader whose bottom is silence (setFaderDecibels, -60 dB floor): the settled gain at
// every rate, block size and level, a start at the silent end, the 10 ms ramp step bound. From the earlier
// module test gain/v2; its checks of the module's row (version, range) are gone with the module.
#include <gsdf/unit_test.h>

#include "tests/helpers/class_adapters.h"
#include "tests/thresholds_read.h"
#include "tests/helpers/render_blocks.h"

#include <memory>

namespace {
using gsdftest::FaderRow;
using namespace gsdftest;
std::unique_ptr<gsdf::JsonValue> gTh;

struct FaderTests : gsdf::UnitTest {
  FaderTests() : UnitTest("gsdf::Gain as a fader", "dsp") {}
  void runTest() override {
    const auto rates = gsdftest::thresholdList(*gTh, "rates_hz"), blocks = gsdftest::thresholdList(*gTh, "block_sizes"), levels = gsdftest::thresholdList(*gTh, "levels_dbfs");
    const double eps = gsdftest::threshold(*gTh, "float_rel_eps"), f = gsdftest::threshold(*gTh, "tone_hz"), rampMs = gsdftest::threshold(*gTh, "ramp_ms");
    for (double rate : rates)
      for (double bd : blocks)
        for (double lv : levels) {
          const std::string tag = std::to_string((int) rate) + "/" + std::to_string((int) bd) + "/" + std::to_string((int) lv);
          const double A = dbToLin(lv);
          const size_t N = (size_t) (0.25 * rate);  // 0.25 s: well past the 10 ms ramp
          const size_t settled = N / 2;
          gsdf::ProcessSpec spec;
          spec.sampleRate = rate;
          spec.maximumBlockSize = 8192;
          for (float g : {-59.0f, -20.0f, 0.0f, 12.0f, -60.0f}) {
            FaderRow m;
            m.prepare(spec);
            auto x = tone(N, f, rate, A);
            auto l = x, r = x;
            renderModule(m, l, r, (size_t) bd, {{0, {g}}});
            const double k = g <= -60.0f ? 0.0 : dbToLin(g);
            double worst = 0;
            bool exact0 = true;
            for (size_t i = settled; i < N; ++i) {
              worst = std::max(worst, std::fabs((double) l[i] - (double) x[i] * k));
              exact0 &= l[i] == 0.0f && r[i] == 0.0f;
            }
            if (g <= -60.0f) expect(exact0, "-60 settles to exactly 0 " + tag);
            else expect(worst <= eps * A * k, "g=" + std::to_string(g) + " err " + std::to_string(worst) + " " + tag);
          }
          {  // started at the silent end (prepareAt), a block at -60 dB is exactly 0 from its first sample;
             // started with prepare() the stage sits at unity and ramps down over 10 ms, which is audible
            FaderRow m;
            m.prepareAt(spec, -60.0f);
            auto x = tone(N, f, rate, A);
            auto l = x, r = x;
            renderModule(m, l, r, (size_t) bd, {{0, {-60.0f}}});
            bool exact0 = true;
            for (size_t i = 0; i < N; ++i) exact0 &= l[i] == 0.0f && r[i] == 0.0f;
            expect(exact0, "started at -60: silent from sample 0 " + tag);
            FaderRow u;
            u.prepareAt(spec, 0.0f);
            auto l2 = x, r2 = x;
            renderModule(u, l2, r2, (size_t) bd, {{0, {0.0f}}});
            expect(l2 == x, "started at 0 dB: untouched " + tag);
            FaderRow cold;  // the contrast: without a start value the first target is reached by a ramp
            cold.prepare(spec);
            auto l3 = x, r3 = x;
            renderModule(cold, l3, r3, (size_t) bd, {{0, {-60.0f}}});
            expect(l3[1] != 0.0f, "the check can fail: prepare() alone starts at unity " + tag);
          }
          {  // the step 0 dB -> -60 dB is a 10 ms ramp
            FaderRow m;
            m.prepare(spec);
            auto x = tone(N, f, rate, A);
            auto l = x, r = x;
            const size_t at = N / 4;
            renderModule(m, l, r, (size_t) bd, {{0, {0.0f}}, {at, {-60.0f}}});
            const double L = rampMs * rate / 1000.0, dxMax = 2 * A * std::sin(M_PI * f / rate);
            // as tests/matrix/render_matrix.cpp: (g_hi dx + A dg/L)(1 + eps), g_hi = 1, dg = 1
            const double bound = (dxMax + A / L) * (1.0 + eps);
            double worst = 0;
            for (size_t i = 1; i < N; ++i) worst = std::max(worst, (double) std::fabs(l[i] - l[i - 1]));
            expect(worst <= bound, "ramp step " + std::to_string(worst) + " > " + std::to_string(bound) + " " + tag);
          }
        }
  }
};
FaderTests t;
}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) return 2;
  gTh = std::make_unique<gsdf::JsonValue>(gsdftest::loadThresholds(argv[1]));
  gsdf::UnitTestRunner runner;
  runner.runAllTests();
  return (runner.getTotalFailures() == 0 && runner.getTotalPasses() > 0) ? 0 : 1;
}
