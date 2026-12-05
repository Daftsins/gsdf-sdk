// Behaviour of gsdf::SidechainDucker: a silent key leaves the input untouched, the amount starts where it is
// told, and the dip and recovery times of a keyed burst train sit inside bounds derived from the follower law
// (tests/helpers/duck_burst.h). From the earlier module test duck/v1.
#include <gsdf/unit_test.h>

#include "tests/helpers/class_adapters.h"
#include "tests/thresholds_read.h"
#include "tests/helpers/duck_burst.h"
#include "tests/helpers/render_blocks.h"

#include <cstdio>
#include <memory>
#include <string>

namespace {
using gsdftest::DuckRow;
using namespace gsdftest;
std::unique_ptr<gsdf::JsonValue> gTh;

// Slack on the dip time, in samples: one for float against the double reference at the crossing, one
// because the gain is only readable where the tone is not near zero (a skipped sample can hide the
// crossing sample itself; gainOf).
constexpr size_t kDipSlack = 2;

struct Result {
  bool ok = true;
  std::string why;
  double firstDipMs = 0, firstBoundMs = 0, worstDipMs = 0, worstBoundMs = 0, recoverMs = 0, recoverBoundMs = 0;
};

std::string tagOf(double rate, size_t block, double lv) {
  return std::to_string((int) rate) + "/" + std::to_string((int) block) + "/" + std::to_string((int) lv);
}

// Renders the train through the module. The module is fed `keyShift` samples late (0 = in time).
Result timing(double rate, size_t block, double lv, size_t keyShift) {
  Result res;
  const double f = gsdftest::threshold(*gTh, "tone_hz"), tolDb = gsdftest::threshold(*gTh, "level_tol_db");
  const size_t on = burstSamples(kBurstOnS, rate);
  // Two bursts, one beat apart, then room for the recovery bound and a tenth of a second: the render
  // must outlast the bound, or a duck that never recovers would not be seen.
  constexpr size_t kBursts = 2;
  const size_t N = (size_t) std::ceil((kBurstFirstS + kBurstPeriodS + kBurstOnS + recoverySeconds(tolDb) + 0.1) * rate);
  const double A = dbToLin(lv);
  const auto x = tone(N, f, rate, A);
  const auto key = burstKey(N, rate, f, kBursts);
  std::vector<float> kd(N, 0.0f);
  for (size_t i = keyShift; i < N; ++i) kd[i] = key[i - keyShift];
  auto l = x, r = x, kl = kd, kr = kd;
  DuckRow m;
  gsdf::ProcessSpec ps;
  ps.sampleRate = rate;
  ps.maximumBlockSize = 8192;
  const float start[3] = {100.0f, (float) kDuckAttackMs, (float) kDuckReleaseMs};
  m.prepareAt(ps, start);
  renderModuleKeyed(m, l, r, kl, kr, block, {{0, {start[0], start[1], start[2]}}});
  const auto g = gainOf(x, l, A);
  const auto ref = referenceDuck(key, rate, 1.0);
  const auto on0 = burstOnsets(N, rate, kBursts);
  auto fail = [&](const std::string& s) { if (res.ok) res.why = s; res.ok = false; };

  // Untouched before the first burst.
  for (size_t i = 0; i < on0[0]; ++i)
    if (!std::isnan(g[i]) && std::fabs(20.0 * std::log10(g[i])) > tolDb) { fail("touched before the first burst at " + std::to_string(i)); break; }

  const size_t lead = burstSamples(0.1, rate);
  for (size_t k = 0; k < on0.size(); ++k) {
    const size_t o = on0[k], from = k == 0 ? 0 : o - lead;
    const size_t m0 = measuredDip(g, from), refc = firstDip(ref, from);
    if (m0 >= g.size()) { fail("burst " + std::to_string(k) + " never dips"); continue; }
    if (m0 < o) fail("burst " + std::to_string(k) + " dips before it starts");
    if (m0 > refc + kDipSlack) fail("burst " + std::to_string(k) + " dips late: " + std::to_string(m0 - o) + " > " + std::to_string(refc + kDipSlack - o));
    if (k == 0) {
      const size_t earliest = o + earliestDipSamples(rate) - 1;
      if (m0 < earliest) fail("first dip earlier than the constant-key law allows");
      res.firstDipMs = 1e3 * (double) (m0 - o) / rate;
      res.firstBoundMs = 1e3 * (double) (refc + kDipSlack - o) / rate;
    }
    res.worstDipMs = std::max(res.worstDipMs, 1e3 * (double) (m0 - o) / rate);
    res.worstBoundMs = std::max(res.worstBoundMs, 1e3 * (double) (refc + kDipSlack - o) / rate);
  }

  // Back within level_tol_db after the last burst, no later than the release law gives.
  const double lim = std::pow(10.0, -tolDb / 20.0);
  const size_t end = on0.back() + on;
  size_t lastLow = 0;
  for (size_t i = 0; i < N; ++i) if (!std::isnan(g[i]) && g[i] < lim) lastLow = i;
  const size_t rec = lastLow + 1;
  res.recoverMs = 1e3 * ((double) rec - (double) end) / rate;
  res.recoverBoundMs = 1e3 * (recoverySeconds(tolDb) + 1.0 / rate);
  if (lastLow < end) fail("the duck never went down after the last burst");
  if (res.recoverMs > res.recoverBoundMs) fail("recovers late");
  return res;
}

struct DuckerTests : gsdf::UnitTest {
  DuckerTests() : UnitTest("gsdf::SidechainDucker", "dsp") {}
  void runTest() override {
    const auto rates = gsdftest::thresholdList(*gTh, "rates_hz"), blocks = gsdftest::thresholdList(*gTh, "block_sizes"), levels = gsdftest::thresholdList(*gTh, "levels_dbfs");
    const double f = gsdftest::threshold(*gTh, "tone_hz");
    for (double rate : rates)
      for (double bd : blocks) {
        const size_t block = (size_t) bd;
        for (double lv : levels) {
          const std::string tag = tagOf(rate, block, lv);
          const double A = dbToLin(lv);
          gsdf::ProcessSpec ps;
          ps.sampleRate = rate;
          ps.maximumBlockSize = 8192;
          const size_t N = (size_t) (0.7 * rate);
          const auto x = tone(N, f, rate, A);
          const auto key = burstKey(N, rate, f);
          const std::vector<float> zeros(N, 0.0f);

          // Silent key: the output is the input, bit for bit, at any amount; the plain process is the
          // keyed one with a silent key.
          for (float amount : {0.0f, 37.0f, 100.0f}) {
            const float p[3] = {amount, 5.0f, 120.0f};
            auto a = x, b = x, kl = zeros, kr = zeros;
            auto a2 = x, b2 = x;
            DuckRow m1, m2;
            m1.prepareAt(ps, p);
            m2.prepareAt(ps, p);
            renderModule(m1, a, a2, block, {{0, {p[0], p[1], p[2]}}});
            renderModuleKeyed(m2, b, b2, kl, kr, block, {{0, {p[0], p[1], p[2]}}});
            expect(a == x && a2 == x, "plain process with no key leaves the input untouched, amount " + std::to_string(amount) + " " + tag);
            expect(b == a && b2 == a2, "plain process equals the keyed one with a silent key " + tag);
          }
          // Amount 0 under a loud key: untouched too.
          {
            const float p[3] = {0.0f, 5.0f, 120.0f};
            auto a = x, a2 = x, kl = key, kr = key;
            DuckRow m;
            m.prepareAt(ps, p);
            renderModuleKeyed(m, a, a2, kl, kr, block, {{0, {p[0], p[1], p[2]}}});
            expect(a == x, "amount 0 % under a full-scale key leaves the input untouched " + tag);
          }
          // The amount smoother starts at the amount it is told: 0 % with a full-scale key from the
          // first sample ducks nothing in the first 12 ms (the SDK example's snap to 1.0 would).
          {
            const float p[3] = {0.0f, 5.0f, 120.0f};
            const std::vector<float> loud(N, 1.0f);
            auto a = x, a2 = x, kl = loud, kr = loud;
            DuckRow m;
            m.prepareAt(ps, p);
            renderModuleKeyed(m, a, a2, kl, kr, block, {{0, {p[0], p[1], p[2]}}});
            const size_t w = (size_t) (0.012 * rate);
            bool same = true;
            for (size_t i = 0; i < w; ++i) same &= a[i] == x[i];
            expect(same, "amount starts at the tuned value, no duck in the first 12 ms " + tag);
          }
          // A hot key cannot invert the signal: the gain is 1 - amount x envelope x 4 clamped at 0, so a full-scale
          // key held at amount 100 % drives the envelope to ~1, the raw gain to -3, and the output to exactly 0
          // (not to -3 x the input). Never the opposite sign of the input, never louder than it.
          {
            const float p[3] = {100.0f, 5.0f, 120.0f};
            const std::vector<float> loud(N, 1.0f);
            auto a = x, a2 = x, kl = loud, kr = loud;
            DuckRow m;
            m.prepareAt(ps, p);
            renderModuleKeyed(m, a, a2, kl, kr, block, {{0, {p[0], p[1], p[2]}}});
            bool noInversion = true, notLouder = true;
            for (size_t i = 0; i < N; ++i) {
              noInversion &= a[i] * x[i] >= 0.0f;
              notLouder &= std::fabs(a[i]) <= std::fabs(x[i]);
            }
            expect(noInversion, "a hot key never flips the signal's sign " + tag);
            expect(notLouder, "ducking never makes the signal louder " + tag);
            // 0.3 s is 60 attack times: the follower is at the key's level and the raw gain is far below 0.
            bool silent = true;
            for (size_t i = (size_t) (0.3 * rate); i < N; ++i) silent &= a[i] == 0.0f;
            expect(silent, "a held full-scale key at 100 % ducks to exactly 0 " + tag);
          }
          // The dip and the recovery.
          {
            const Result r = timing(rate, block, lv, 0);
            expect(r.ok, "timing " + tag + ": " + r.why);
            std::printf("ducker %s: first dip %.4f ms (bound %.4f), worst dip %.4f ms (bound %.4f), recovery %.1f ms (bound %.1f)\n",
                        tag.c_str(), r.firstDipMs, r.firstBoundMs, r.worstDipMs, r.worstBoundMs, r.recoverMs, r.recoverBoundMs);
          }
        }
        // Rule 8: the same check against a key read one block late must fail wherever a block is longer
        // than the check's slack (a one-sample lateness at block 1 is inside the derived bound).
        if (block > kDipSlack)
          for (double lv : levels) {
            const Result r = timing(rate, block, lv, block);
            expect(!r.ok, "a key read one block late must fail the timing check " + tagOf(rate, block, lv));
            if (!r.ok) std::printf("ducker late key %s fails as it must: %s\n", tagOf(rate, block, lv).c_str(), r.why.c_str());
          }
      }
  }
};
DuckerTests t;
}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) return 2;
  gTh = std::make_unique<gsdf::JsonValue>(gsdftest::loadThresholds(argv[1]));
  gsdf::UnitTestRunner runner;
  runner.runAllTests();
  return (runner.getTotalFailures() == 0 && runner.getTotalPasses() > 0) ? 0 : 1;
}
