// Clean-render matrix (REQ-07, rule P2): rate x block size x level, with the gain knob swept across its
// whole range, through the real CLAP wrapper. Every limit comes from tests/thresholds.json, with the
// derivation in the comment beside the check. No NaN, no click, no DC, no unexpected silence.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

#include <gsdf/testing/clap_test_host.h>
#include "../thresholds_read.h"

using gsdf::testing::ClapTestHost;
using gsdf::testing::ParamEvent;

namespace {

// The knob timeline of the task: dB values sent at (or at the first block start after) these seconds.
// Covers the parameter's whole range (-60..+12 dB, gain row of module gain/v1) and returns to unity.
constexpr double kEventSec[] = {0.0, 0.5, 1.0, 1.5};
constexpr double kEventDb[] = {0.0, -60.0, 12.0, 0.0};
constexpr int kNumEvents = 4;
constexpr double kRenderSec = 2.0;     // task: 2.0 s per render
constexpr double kMinWindowSec = 0.25; // the level tolerance in thresholds.json assumes >= 0.25 s windows

int g_fail = 0;

struct Result {
  double clickRatio = 0, levelErrDb = 0, dcRatio = 0;
  bool ok = true;
};

uint32_t g_channels = 2;  // the layout being run: the matrix runs once per main bus width (REQ-22)

void fail(double rate, uint32_t block, double level, const char* check, const char* detail) {
  std::printf("  FAIL %u ch rate=%.0f block=%u level=%.0f dBFS: %s (%s)\n", g_channels, rate, block, level, check, detail);
  ++g_fail;
}

// The output channels the layout has: right exists only in stereo.
std::vector<const std::vector<float>*> channelsOf(const std::vector<float>& l, const std::vector<float>& r) {
  std::vector<const std::vector<float>*> v = {&l};
  if (g_channels > 1) v.push_back(&r);
  return v;
}

Result render(const gsdf::JsonValue& th, double rate, uint32_t block, double levelDb) {
  Result r;
  const double kPi = std::acos(-1.0);
  const double f = gsdftest::threshold(th, "tone_hz");
  const double eps = gsdftest::threshold(th, "float_rel_eps");
  const double tolDb = gsdftest::threshold(th, "level_tol_db");
  const double L = gsdftest::threshold(th, "ramp_ms") * rate / 1000.0;  // ramp length in samples
  const double A = std::pow(10.0, levelDb / 20.0);
  const uint32_t total = (uint32_t)std::llround(kRenderSec * rate);

  ClapTestHost host;
  if (!host.open() || !host.selectChannels(g_channels) || !host.activate(rate, 1, block) || !host.startProcessing()) {
    fail(rate, block, levelDb, "open", "cannot open the plugin");
    r.ok = false;
    return r;
  }
  // The plugin delays the signal by the latency it reports, which a host compensates for: output
  // sample n + latency is input time n. Read once the plugin is active, as a host does (P3).
  const uint32_t latency = host.latency();
  std::vector<float> inL(block), inR(block);
  std::vector<float> outL(block), outR(block);
  std::vector<float> yL(total), yR(total);
  float* in[2] = {inL.data(), inR.data()};
  float* out[2] = {outL.data(), outR.data()};

  uint32_t delivered[kNumEvents];
  int next = 0;
  for (uint32_t pos = 0; pos < total; pos += block) {
    const uint32_t n = std::min(block, total - pos);
    for (uint32_t i = 0; i < n; ++i) {
      const double ph = 2.0 * kPi * f * (double)(pos + i) / rate;
      inL[i] = (float)(A * std::sin(ph));
      inR[i] = (float)(A * std::cos(ph));  // +90 degrees
    }
    ParamEvent ev{0, 0, 0.0};
    uint32_t nEv = 0;
    if (next < kNumEvents && (double)pos >= kEventSec[next] * rate) {
      ev.value = kEventDb[next];
      delivered[next++] = pos;
      nEv = 1;
    }
    if (!host.process(in, out, g_channels, n, &ev, nEv)) {
      fail(rate, block, levelDb, "process", "plugin reported an error");
      r.ok = false;
      break;
    }
    std::copy(outL.begin(), outL.begin() + n, yL.begin() + pos);
    if (g_channels > 1) std::copy(outR.begin(), outR.begin() + n, yR.begin() + pos);
  }
  host.stopProcessing();
  host.close();
  if (!r.ok) return r;
  if (next != kNumEvents) { fail(rate, block, levelDb, "harness", "not every gain event was delivered"); r.ok = false; return r; }

  // Linear gain of each segment [delivered[i], delivered[i+1]).
  double g[kNumEvents], dgMax = 0;
  for (int i = 0; i < kNumEvents; ++i) {
    g[i] = std::pow(10.0, kEventDb[i] / 20.0);
    if (i) dgMax = std::max(dgMax, std::fabs(g[i] - g[i - 1]));
  }
  auto segEnd = [&](int i) { return i + 1 < kNumEvents ? delivered[i + 1] : total; };

  // 1. finite
  for (const std::vector<float>* y : channelsOf(yL, yR))
    for (uint32_t n = 0; n < total; ++n)
      if (!std::isfinite((*y)[n])) { fail(rate, block, levelDb, "finite", "NaN or Inf in the output"); r.ok = false; return r; }

  // 2. clicks. Judged from output sample `latency`, where input time 0 emerges (the samples before it
  // are the plugin's pre-roll, not signal). The gain events are consumed by the output stage, which
  // sits after the delay, so they take effect at output time as delivered: not shifted. y = g*x so dy = g*dx + x*dg; |dx| <= 2A sin(pi f/fs); a ramp of L samples changes g by
  // at most dg/L per sample; g in force in [n - L - block, n] is bounded by g_hi.
  const double dxMax = 2.0 * A * std::sin(kPi * f / rate);
  for (const std::vector<float>* y : channelsOf(yL, yR))
    for (uint32_t n = latency + 1; n < total; ++n) {
      double gHi = 0;
      const double lo = (double)n - L - (double)block;
      for (int i = 0; i < kNumEvents; ++i)
        if ((double)delivered[i] <= (double)n && (double)segEnd(i) > lo) gHi = std::max(gHi, g[i]);
      const double bound = (gHi * dxMax + A * dgMax / L) * (1.0 + eps);
      const double d = std::fabs((double)(*y)[n] - (double)(*y)[n - 1]);
      r.clickRatio = std::max(r.clickRatio, d / bound);
    }
  if (r.clickRatio > 1.0) { fail(rate, block, levelDb, "click", "step between samples above the ramp bound"); r.ok = false; }

  // 3. settled windows: from 10 ms after one delivery to the next, or the end.
  for (int i = 0; i < kNumEvents; ++i) {
    const uint32_t a = delivered[i] + (uint32_t)std::ceil(L), b = segEnd(i);
    const double T = (double)(b - a) / rate;
    if (T < kMinWindowSec) { fail(rate, block, levelDb, "harness", "settled window shorter than 0.25 s"); r.ok = false; return r; }
    const double expect = A * g[i] / std::sqrt(2.0);
    const double dcBound = 2.0 * A * g[i] / (2.0 * kPi * f * T) * (1.0 + eps);
    for (const std::vector<float>* y : channelsOf(yL, yR)) {
      double sum = 0, sq = 0;
      for (uint32_t n = a; n < b; ++n) { sum += (*y)[n]; sq += (double)(*y)[n] * (*y)[n]; }
      const double rms = std::sqrt(sq / (b - a)), mean = sum / (b - a);
      const double errDb = std::fabs(20.0 * std::log10(rms / expect));
      r.levelErrDb = std::max(r.levelErrDb, errDb);
      r.dcRatio = std::max(r.dcRatio, std::fabs(mean) / dcBound);
      if (!(errDb <= tolDb)) { fail(rate, block, levelDb, "level", "RMS off the expected level"); r.ok = false; }
    }
  }
  if (r.dcRatio > 1.0) { fail(rate, block, levelDb, "dc", "mean above the partial-cycle bound"); r.ok = false; }
  return r;
}

}  // namespace

int main(int argc, char** argv) {
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  if (argc < 2) { std::fprintf(stderr, "usage: render_matrix thresholds.json\n"); return 2; }
  const gsdf::JsonValue th = gsdftest::loadThresholds(argv[1]);
  int count = 0;
  // Mono and stereo: a new loop dimension, every threshold unchanged.
  for (uint32_t channels : {1u, 2u})
   for (double rate : gsdftest::thresholdList(th, "rates_hz"))
    for (double blk : gsdftest::thresholdList(th, "block_sizes"))
      for (double lvl : gsdftest::thresholdList(th, "levels_dbfs")) {
        g_channels = channels;
        const Result r = render(th, rate, (uint32_t)blk, lvl);
        ++count;
        std::printf("%-4s %u ch rate=%6.0f block=%5.0f level=%4.0f dBFS  worst click ratio %.4f (limit 1)  level error %.5f dB (limit %.3f)  DC ratio %.4f (limit 1)\n",
                    r.ok ? "ok" : "FAIL", channels, rate, blk, lvl, r.clickRatio, r.levelErrDb, gsdftest::threshold(th, "level_tol_db"), r.dcRatio);
      }
  std::printf("%d renders: %s\n", count, g_fail ? "RENDER MATRIX FAILED" : "RENDER MATRIX PASSED");
  return g_fail ? 1 : 0;
}
