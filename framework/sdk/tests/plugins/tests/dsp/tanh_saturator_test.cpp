// Behaviour of gsdf::OversampledTanhSaturator: latency 28 in both qualities, unity small-signal gain, live and
// offline differ and stay bounded, a quality flip mid-tone does not jump. From the earlier module test shape/v1.
#include <gsdf/unit_test.h>

#include "tests/helpers/class_adapters.h"
#include "tests/thresholds_read.h"
#include "tests/helpers/render_blocks.h"

#include <memory>

namespace {
using gsdftest::ShapeRow;
using namespace gsdftest;
std::unique_ptr<gsdf::JsonValue> gTh;

double rms(const std::vector<float>& x, size_t a, size_t n) {
  double s = 0;
  for (size_t i = 0; i < n; ++i) s += (double) x[a + i] * x[a + i];
  return std::sqrt(s / (double) n);
}

struct TanhSaturatorTests : gsdf::UnitTest {
  TanhSaturatorTests() : UnitTest("gsdf::OversampledTanhSaturator", "dsp") {}
  void runTest() override {
    const auto rates = gsdftest::thresholdList(*gTh, "rates_hz"), blocks = gsdftest::thresholdList(*gTh, "block_sizes"), levels = gsdftest::thresholdList(*gTh, "levels_dbfs");
    const double eps = gsdftest::threshold(*gTh, "float_rel_eps"), f = gsdftest::threshold(*gTh, "tone_hz"), tolDb = gsdftest::threshold(*gTh, "level_tol_db");
    for (double rate : rates)
      for (double bd : blocks)
        for (double lv : levels) {
          const std::string tag = std::to_string((int) rate) + "/" + std::to_string((int) bd) + "/" + std::to_string((int) lv);
          const double A = dbToLin(lv);
          gsdf::ProcessSpec spec;
          spec.sampleRate = rate;
          spec.maximumBlockSize = 8192;
          for (bool off : {false, true}) {  // impulse at -40 dBFS peaks at the reported 28
            spec.offline = off;
            ShapeRow m;
            m.prepare(spec);
            expect(m.latencySamples() == 28, "latency 28");
            const size_t N = 200;
            std::vector<float> l(N, 0.0f), r(N, 0.0f);
            l[0] = (float) dbToLin(-40.0);
            renderModule(m, l, r, (size_t) bd, {{0, {2.0f}}});
            size_t pk = 0;
            for (size_t i = 0; i < N; ++i) if (std::fabs(l[i]) > std::fabs(l[pk])) pk = i;
            expect(pk == 28, "impulse peak at 28, got " + std::to_string(pk) + " off=" + (off ? "1 " : "0 ") + tag);
          }
          for (bool off : {false, true}) {  // drive 1 at -40 dBFS: slope of tanh at 0 is 1
            spec.offline = off;
            ShapeRow m;
            m.prepare(spec);
            const size_t N = (size_t) (0.5 * rate), W = (size_t) (0.25 * rate), a = N / 4;
            auto x = tone(N, f, rate, dbToLin(-40.0));
            auto l = x, r = x;
            renderModule(m, l, r, (size_t) bd, {{0, {1.0f}}});
            std::vector<float> in(x.begin() + (long) a, x.end());
            const double g = 20.0 * std::log10(rms(l, a + 28, W) / rms(x, a, W));
            expect(std::fabs(g) <= tolDb, "drive-1 gain " + std::to_string(g) + " dB " + tag);
          }
          {  // the qualities differ, both finite and bounded by tanh
            const size_t N = (size_t) (0.1 * rate);
            std::vector<float> out[2];
            for (int off = 0; off < 2; ++off) {
              spec.offline = off != 0;
              ShapeRow m;
              m.prepare(spec);
              auto x = tone(N, f, rate, A);
              auto l = x, r = x;
              renderModule(m, l, r, (size_t) bd, {{0, {20.0f}}});
              out[off] = l;
              bool ok = true;
              // tanh is bounded by 1 only before the down-filter; the filter rings on a clipped
              // wave. Bound: Gibbs overshoot of a lowpass-filtered step, 8.95 %, rounded outward
              // to 9 % (an ideal brick-wall is the worst case; measured here: 0.5 %).
              for (float v : l) ok &= std::isfinite(v) && std::fabs(v) <= 1.09f;
              expect(ok, "finite and within the tanh bound plus filter overshoot " + tag);
            }
            double diff = 0;
            for (size_t i = 0; i < N; ++i) diff = std::max(diff, (double) std::fabs(out[0][i] - out[1][i]));
            // "differs": above float noise (float_rel_eps of full scale)
            if (lv > -40) expect(diff > eps, "live and offline differ " + tag);
          }
          for (bool startOff : {false, true}) {  // a flip mid-tone: no jump beyond the tone's own step
            spec.offline = startOff;
            ShapeRow m;
            m.prepare(spec);
            const size_t N = (size_t) (0.3 * rate), flipAt = N / 2;
            auto x = tone(N, f, rate, A);
            auto l = x, r = x;
            size_t pos = 0;
            while (pos < N) {
              if (pos == flipAt) m.setOffline(!startOff);
              size_t n = std::min((size_t) bd, N - pos);
              if (pos < flipAt) n = std::min(n, flipAt - pos);
              float* ch[2] = {l.data() + pos, r.data() + pos};
              gsdf::AudioBlock<float> blk(ch, 2, n);
              const float drive = 1.0f;
              m.process(blk, &drive);
              pos += n;
            }
            const double bound = 2 * A * std::sin(M_PI * f / rate) * (1.0 + eps);
            double worst = 0;
            // Skip the start-up: the cascade's support is 2*28+1 samples, and steps inside it are
            // the filter filling with the tone, not the flip.
            for (size_t i = 2 * 28 + 2; i < N; ++i) worst = std::max(worst, (double) std::fabs(l[i] - l[i - 1]));
            expect(worst <= bound, "flip step " + std::to_string(worst) + " > " + std::to_string(bound) + " " + tag);
          }
        }
  }
};
TanhSaturatorTests t;
}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) return 2;
  gTh = std::make_unique<gsdf::JsonValue>(gsdftest::loadThresholds(argv[1]));
  gsdf::UnitTestRunner runner;
  runner.runAllTests();
  return (runner.getTotalFailures() == 0 && runner.getTotalPasses() > 0) ? 0 : 1;
}
