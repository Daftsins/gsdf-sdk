// A preset change while audio plays sounds like host automation of the same jump, not like a cut (plan 04-04,
// REQ-31). The plugin's own source goes through the shared in-process CLAP host.
//
//   preset_live <thresholds.json> click            expect: every case passes
//   preset_live <thresholds.json> click_selftest   the cut passed as the preset change: must report FAIL (rule 8)
//
// P: A playing, the preset bar's load(B) between two process calls. Q: the same, but B's four values arrive as
// CLAP param events at offset 0 of the block that follows. S: the hard cut, steady A before the change point and
// steady B from it. Rates, blocks, levels and the tolerance come from tests/thresholds.json.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

// Included, not linked beside, so the SDK's own wrapper code is the code under test.
#include "../../test/plugin.cpp"

#include <gsdf/testing/clap_test_host.h>
#include "../thresholds_read.h"
#include "../helpers/render_blocks.h"
#include "preset_live_common.h"

using namespace presetlive;
using Vec = std::vector<float>;

namespace {

int g_fail = 0;
void check(bool ok, const std::string& what) {
  if (ok) return;
  ++g_fail;
  if (g_fail <= 30) std::printf("FAIL %s\n", what.c_str());
}

struct Out {
  Vec l, r;
  bool ok = false;
};

enum class Change { None, Load, Events };

// Renders `x` (both channels) through the plugin. `start`: the values set at block 0 as events (null = the
// defaults, which are preset A). `change` happens before the block that begins at sample `at`.
Out render(double rate, uint32_t block, const Vec& x, const double* start, Change change, size_t at) {
  Out res;
  ClapTestHost h;
  if (!h.open() || !h.activate(rate, 1, block) || !h.startProcessing()) return res;
  const int indexB = change == Change::Load ? indexOf(h, kNameB) : -1;
  if (change == Change::Load && indexB < 0) return res;
  Vec bl(block), br(block), ol(block), orr(block);
  float* in[2] = {bl.data(), br.data()};
  float* out[2] = {ol.data(), orr.data()};
  res.l.assign(x.size(), 0.0f);
  res.r.assign(x.size(), 0.0f);
  ParamEvent first[kParams], later[kParams];
  for (uint32_t i = 0; i < kParams; ++i) {
    if (start) first[i] = {0, i, start[i]};
    later[i] = {0, i, kB[i]};
  }
  for (size_t pos = 0; pos < x.size(); pos += block) {
    const uint32_t n = (uint32_t) std::min<size_t>(block, x.size() - pos);
    std::copy(x.begin() + (long) pos, x.begin() + (long) (pos + n), bl.begin());
    std::copy(x.begin() + (long) pos, x.begin() + (long) (pos + n), br.begin());
    const ParamEvent* ev = nullptr;
    uint32_t nEv = 0;
    if (pos == 0 && start) { ev = first; nEv = kParams; }
    if (pos == at && change == Change::Events) { ev = later; nEv = kParams; }
    if (pos == at && change == Change::Load) {
      std::string why;
      if (!presetsOf(h).load(indexB, &why)) { std::printf("load refused: %s\n", why.c_str()); return res; }
    }
    if (!h.process(in, out, 2, n, ev, nEv)) return res;
    std::copy(ol.begin(), ol.begin() + n, res.l.begin() + (long) pos);
    std::copy(orr.begin(), orr.begin() + n, res.r.begin() + (long) pos);
  }
  h.stopProcessing();
  h.close();
  res.ok = true;
  return res;
}

double maxAbs(const Vec& v) {
  double m = 0;
  for (float s : v) m = std::max(m, (double) std::fabs(s));
  return m;
}
double maxStep(const Vec& v) {
  double m = 0;
  for (size_t i = 1; i < v.size(); ++i) m = std::max(m, std::fabs((double) v[i] - (double) v[i - 1]));
  return m;
}
double maxStep(const Out& o) { return std::max(maxStep(o.l), maxStep(o.r)); }
// Largest |a - b| over both channels, relative to the largest |b| (no free normalisation).
double relDiff(const Out& a, const Out& b) {
  if (a.l.size() != b.l.size()) return 1e9;
  double d = 0, peak = std::max(maxAbs(b.l), maxAbs(b.r));
  for (size_t i = 0; i < a.l.size(); ++i)
    d = std::max({d, std::fabs((double) a.l[i] - b.l[i]), std::fabs((double) a.r[i] - b.r[i])});
  return peak == 0.0 ? d : d / peak;
}
bool finite(const Out& o) {
  for (float s : o.l) if (!std::isfinite(s)) return false;
  for (float s : o.r) if (!std::isfinite(s)) return false;
  return true;
}

// Mean and peak of the last whole number of tone cycles within 0.1 s: the settled sound after the change (a DC
// offset or silence shows here). `n` returns the window length: a window off by up to one sample from whole
// cycles leaves a mean of at most peak / n.
void tailStats(const Out& o, double rate, double toneHz, size_t& n, double& mean, double& peak) {
  const double cycles = std::floor(0.1 * toneHz);
  n = (size_t) std::llround(cycles * rate / toneHz);
  const size_t from = o.l.size() - n;
  double sum = 0;
  peak = 0;
  for (size_t i = from; i < o.l.size(); ++i) { sum += o.l[i]; peak = std::max(peak, (double) std::fabs(o.l[i])); }
  mean = sum / (double) n;
}

int clickMode(const gsdf::JsonValue& th, bool selftest) {
  sandbox(selftest ? "click_selftest" : "click");
  if (!savePreset(kNameA, kA) || !savePreset(kNameB, kB)) { std::printf("FAIL cannot save presets A and B\n"); return 1; }
  const double eps = gsdftest::threshold(th, "float_rel_eps");
  double minPQ = 1e9, maxPQ = 0, minPS = 1e9, maxPS = 0, minStepRatio = 1e9, maxStepRatio = 0;
  int cases = 0;
  for (double rate : gsdftest::thresholdList(th, "rates_hz"))
    for (double blockD : gsdftest::thresholdList(th, "block_sizes"))
      for (double level : gsdftest::thresholdList(th, "levels_dbfs")) {
        const uint32_t block = (uint32_t) blockD;
        const size_t total = (size_t) std::llround(0.5 * rate);
        // The change point: the first block start at or after 0.25 s, wherever this host's blocks fall.
        const size_t at = (size_t) std::ceil(0.25 * rate / block) * block;
        const Vec x = gsdftest::tone(total, gsdftest::threshold(th, "tone_hz"), rate, gsdftest::dbToLin(level));
        const std::string t = std::to_string((int) rate) + " Hz, block " + std::to_string(block) + ", " + std::to_string((int) level) + " dBFS";
        Out P = render(rate, block, x, nullptr, Change::Load, at);
        const Out Q = render(rate, block, x, nullptr, Change::Events, at);
        const Out steadyA = render(rate, block, x, nullptr, Change::None, at);
        const Out steadyB = render(rate, block, x, kB, Change::None, at);
        check(P.ok && Q.ok && steadyA.ok && steadyB.ok && at < total, t + ": the four renders ran");
        if (!(P.ok && Q.ok && steadyA.ok && steadyB.ok)) continue;
        Out S = steadyA;
        for (size_t i = at; i < total; ++i) { S.l[i] = steadyB.l[i]; S.r[i] = steadyB.r[i]; }
        if (selftest) P = S;  // rule 8: the comparison must tell a cut from a smoothed change
        const double pq = relDiff(P, Q), ps = relDiff(P, S);
        const double sp = maxStep(P), sq = maxStep(Q);
        std::printf("%s: relDiff(P,Q)=%.3e relDiff(P,S)=%.3e maxStep P=%.5f Q=%.5f S=%.5f\n", t.c_str(), pq, ps, sp, sq, maxStep(S));
        double mean, peak;
        size_t win;
        tailStats(P, rate, gsdftest::threshold(th, "tone_hz"), win, mean, peak);
        std::printf("   settled tail: mean %.3e, peak %.5f\n", mean, peak);
        check(peak > 0, t + ": the settled sound is silent");
        check(std::fabs(mean) <= peak / (double) win, t + ": DC offset " + std::to_string(mean));
        check(finite(P), t + ": a NaN or Inf in the preset change render");
        check(pq <= eps, t + ": preset change differs from automation of the same jump by " + std::to_string(pq));
        check(ps > eps, t + ": preset change equals the hard cut (relDiff " + std::to_string(ps) + "): the change is instant");
        check(sp <= sq * (1.0 + eps), t + ": preset change has a larger step " + std::to_string(sp) + " than automation " + std::to_string(sq));
        minPQ = std::min(minPQ, pq); maxPQ = std::max(maxPQ, pq);
        minPS = std::min(minPS, ps); maxPS = std::max(maxPS, ps);
        const double ratio = sq > 0 ? sp / sq : 0;
        minStepRatio = std::min(minStepRatio, ratio); maxStepRatio = std::max(maxStepRatio, ratio);
        ++cases;
      }
  std::printf("%d cases: relDiff(P,Q) %.3e..%.3e, relDiff(P,S) %.3e..%.3e, maxStep P/Q %.6f..%.6f\n", cases, minPQ, maxPQ, minPS, maxPS,
              minStepRatio, maxStepRatio);
  return g_fail ? 1 : 0;
}

}  // namespace

int main(int argc, char** argv) {
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  if (argc < 3) { std::fprintf(stderr, "usage: preset_live thresholds.json click|click_selftest\n"); return 2; }
  const gsdf::JsonValue th = gsdftest::loadThresholds(argv[1]);
  const std::string mode = argv[2];
  int rc;
  if (mode == "click") rc = clickMode(th, false);
  else if (mode == "click_selftest") rc = clickMode(th, true);
  else { std::fprintf(stderr, "unknown mode\n"); return 2; }
  std::printf("%s %s (%d failures)\n", mode.c_str(), rc ? "FAILED" : "PASSED", g_fail);
  return rc;
}
