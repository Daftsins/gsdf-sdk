// GSDF Test, played through the real CLAP wrapper and compared with a reference (plan 01-03).
//   plugin_test latency | blend | offline | license-free | layouts | sidechain | sidechain_unplugged  <thresholds.json>
//   plugin_test listen-duck <thresholds.json> <out dir>      (not a ctest: WAVs to listen to)
// One executable, one mode per ctest. Rates, block sizes, levels and tolerances come from
// tests/thresholds.json, never repeated here. The reference the host path is judged against is
// helpers/reference_chain.h: the plugin's signal flow composed by hand from the SDK's classes. The licence slot with
// a blocking test slot is tests/license_plugin/license_plugin_test.cpp (it needs its own translation unit).
#include <gsdf/license_slot.h>
#include <gsdf/tanh_saturator.h>

#include <gsdf/testing/clap_test_host.h>
#include "tests/thresholds_read.h"
#include "tests/helpers/duck_burst.h"
#include "tests/helpers/reference_chain.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <cmath>
#include <cstdio>
#include <string>
#include <thread>
#include <vector>

namespace {
using gsdf::testing::ClapTestHost;
using gsdf::testing::ParamEvent;
using Vec = std::vector<float>;

// The plugin's parameter rows (positional: the row order is the identity).
constexpr uint32_t kGain = 0, kMix = 1, kDrive = 2, kDuck = 3;

int gFails = 0;
void check(bool ok, const std::string& what) {
  if (ok) return;
  if (++gFails <= 30) std::printf("FAIL %s\n", what.c_str());
}
std::string tag(double rate, double block, const std::string& more = "") {
  return std::to_string((int) rate) + " Hz, block " + std::to_string((int) block) + (more.empty() ? "" : ", " + more);
}

struct Rendered {
  Vec l, r;
  uint32_t latency = 0;
  bool ok = false;
};

// The plugin through the host. `events` are delivered at sample 0 of the first block. `offlineFirst`:
// the render mode is set before activate. `flipAt` >= 0: the host switches to offline just before the
// block that holds that sample, while the plugin is processing (as REAPER does at the start of a bounce).
// `channels`: the main bus width the host picks (1: only inL is used, res.r stays silent). `key`: the
// sidechain, both channels of the key port carry it; null = nothing routed (a port with no channels).
Rendered renderHost(double rate, uint32_t block, const Vec& inL, const Vec& inR, const std::vector<ParamEvent>& events,
                    bool offlineFirst, long flipAt = -1, uint32_t channels = 2, const Vec* key = nullptr) {
  Rendered res;
  ClapTestHost host;
  if (!host.open()) return res;
  if (!host.selectChannels(channels)) return res;
  if (offlineFirst && !host.setOffline(true)) return res;
  if (!host.activate(rate, 1, block) || !host.startProcessing()) return res;
  res.latency = host.latency();
  const size_t total = inL.size();
  Vec bl(block), br(block), ol(block), orr(block), kb(block);
  float* in[2] = {bl.data(), br.data()};
  float* out[2] = {ol.data(), orr.data()};
  const float* kp[2] = {kb.data(), kb.data()};
  res.l.assign(total, 0.0f);
  res.r.assign(total, 0.0f);
  bool flipped = false;
  for (size_t pos = 0; pos < total; pos += block) {
    const uint32_t n = (uint32_t) std::min<size_t>(block, total - pos);
    if (flipAt >= 0 && !flipped && (long) (pos + n) > flipAt) {
      if (!host.setOffline(true)) return res;
      flipped = true;
    }
    std::copy(inL.begin() + (long) pos, inL.begin() + (long) (pos + n), bl.begin());
    std::copy(inR.begin() + (long) pos, inR.begin() + (long) (pos + n), br.begin());
    if (key) std::copy(key->begin() + (long) pos, key->begin() + (long) (pos + n), kb.begin());
    const bool first = pos == 0;
    if (!host.process(in, out, channels, n, first ? events.data() : nullptr, first ? (uint32_t) events.size() : 0,
                      key ? kp : nullptr, key ? 2u : 0u))
      return res;
    std::copy(ol.begin(), ol.begin() + n, res.l.begin() + (long) pos);
    if (channels > 1) std::copy(orr.begin(), orr.begin() + n, res.r.begin() + (long) pos);
  }
  host.stopProcessing();
  host.close();
  res.ok = true;
  return res;
}

// The reference chain (helpers/reference_chain.h) in one quality, stereo or mono, held controls `ctl` = gain, mix, drive, duck.
Rendered renderChain(double rate, uint32_t block, bool offline, const Vec& inL, const Vec& inR, const std::vector<float>& ctl,
                     uint32_t channels = 2, const Vec* key = nullptr, bool withDuck = true) {
  Rendered res;
  const auto o = gsdftest::chain::render(rate, block, channels, offline, inL, inR, ctl.data(), key, withDuck);
  res.l = o.l;
  res.r = o.r;
  res.latency = (uint32_t) o.latency;
  res.ok = true;
  return res;
}

// What the saturator reports, from the SDK class itself (the source of the 28).
int shapeLatency(double, uint32_t) { return gsdf::OversampledTanhSaturator::latencySamples(); }

double maxAbs(const Vec& v) {
  double m = 0;
  for (float x : v) m = std::max(m, (double) std::fabs(x));
  return m;
}
double maxStep(const Vec& v) {
  double m = 0;
  for (size_t i = 1; i < v.size(); ++i) m = std::max(m, std::fabs((double) v[i] - (double) v[i - 1]));
  return m;
}
// Largest |a - b| over both channels, relative to the largest |b|.
double relDiff(const Rendered& a, const Rendered& b) {
  if (a.l.size() != b.l.size()) return 1e9;
  double d = 0, peak = std::max(maxAbs(b.l), maxAbs(b.r));
  for (size_t i = 0; i < a.l.size(); ++i)
    d = std::max({d, std::fabs((double) a.l[i] - b.l[i]), std::fabs((double) a.r[i] - b.r[i])});
  return peak == 0.0 ? d : d / peak;
}

// Both channels in, one sample of `amp` at index `at`, nothing else.
void impulse(size_t total, size_t at, double amp, Vec& l, Vec& r) {
  l.assign(total, 0.0f);
  r.assign(total, 0.0f);
  l[at] = r[at] = (float) amp;
}

// Settle: every smoother in the plugin (the 10 ms gain ramp, ramp_ms in thresholds.json) is done long
// before this. 10 x the ramp is a margin, not a fit.
size_t settleSamples(const gsdf::JsonValue& th, double rate) { return (size_t) std::ceil(10.0 * gsdftest::threshold(th, "ramp_ms") * rate / 1000.0); }

size_t argmaxAbs(const Vec& v, bool* unique) {
  size_t at = 0;
  for (size_t i = 0; i < v.size(); ++i)
    if (std::fabs(v[i]) > std::fabs(v[at])) at = i;
  size_t same = 0;
  for (size_t i = 0; i < v.size(); ++i) same += std::fabs(v[i]) == std::fabs(v[at]);
  *unique = same == 1;
  return at;
}

// ---- REQ-13: an impulse lands on sample 0 after the host compensates for the reported latency.
int latencyMode(const gsdf::JsonValue& th) {
  const double level = gsdftest::thresholdList(th, "levels_dbfs")[0];  // -40 dBFS: shape/v1's small-signal region
  const double amp = gsdftest::dbToLin(level);
  for (double rate : gsdftest::thresholdList(th, "rates_hz"))
    for (double blk : gsdftest::thresholdList(th, "block_sizes"))
      for (double mix : {0.0, 50.0, 100.0}) {
        const uint32_t block = (uint32_t) blk;
        const size_t P = settleSamples(th, rate);
        const size_t total = P + 512;
        Vec l, r;
        impulse(total, P, amp, l, r);
        const std::vector<ParamEvent> ev = {{0, kMix, mix}, {0, kDrive, 1.0}};
        const Rendered o = renderHost(rate, block, l, r, ev, false);
        const std::string t = tag(rate, blk, "mix " + std::to_string((int) mix) + " %");
        check(o.ok, t + ": render ran");
        if (!o.ok) continue;
        check((int) o.latency == shapeLatency(rate, block),
              t + ": reported latency " + std::to_string(o.latency) + ", the shaper's is " + std::to_string(shapeLatency(rate, block)));
        for (const Vec* y : {&o.l, &o.r}) {
          bool unique = false;
          const size_t at = argmaxAbs(*y, &unique);
          check(unique && at == P + o.latency,
                t + ": peak at " + std::to_string((long) at - (long) P) + " after the impulse, reported latency " + std::to_string(o.latency));
        }
      }
  return gFails ? 1 : 0;
}

// ---- REQ-14 through the plugin: dry and wet add in phase.
int blendMode(const gsdf::JsonValue& th) {
  const double level = gsdftest::thresholdList(th, "levels_dbfs")[0];
  const double A = gsdftest::dbToLin(level), tolDb = gsdftest::threshold(th, "level_tol_db");
  // test.gsdf's mix curve at 50 %: both paths -3.01 dB (20 log10 cos(pi/4) rounded to 0.01 dB, the
  // test.gsdf's own numbers). The shaper at drive 1 and -40 dBFS is tanh in its small-signal region: slope 1.
  const double kLegDb = -3.01, kSlope = 1.0;
  const double predicted = A * (gsdftest::dbToLin(kLegDb) + gsdftest::dbToLin(kLegDb) * kSlope) / std::sqrt(2.0);
  const double comb = A * std::sqrt(2.0) * gsdftest::dbToLin(kLegDb) / std::sqrt(2.0);  // what an uncorrelated sum gives
  check(std::fabs(20.0 * std::log10(comb / predicted)) > 10.0 * tolDb, "the check can tell an in-phase sum from a comb");
  for (double rate : gsdftest::thresholdList(th, "rates_hz"))
    for (double blk : gsdftest::thresholdList(th, "block_sizes")) {
      const uint32_t block = (uint32_t) blk;
      const size_t total = (size_t) std::llround(0.6 * rate);  // window 0.3 s >= the 0.25 s level_tol_db assumes
      const size_t a = total / 2;
      Vec x = gsdftest::tone(total, gsdftest::threshold(th, "tone_hz"), rate, A);
      const std::vector<ParamEvent> ev = {{0, kMix, 50.0}, {0, kDrive, 1.0}};
      const Rendered o = renderHost(rate, block, x, x, ev, false);
      check(o.ok, tag(rate, blk) + ": render ran");
      if (!o.ok) continue;
      for (const Vec* y : {&o.l, &o.r}) {
        double sq = 0;
        for (size_t i = a; i < total; ++i) sq += (double) (*y)[i] * (*y)[i];
        const double rms = std::sqrt(sq / (double) (total - a));
        const double err = std::fabs(20.0 * std::log10(rms / predicted));
        check(err <= tolDb, tag(rate, blk) + ": level off by " + std::to_string(err) + " dB (limit " + std::to_string(tolDb) + ")");
      }
    }
  return gFails ? 1 : 0;
}

// ---- REQ-19: a bounce uses the offline quality, playback the live one, same latency, no jump on a flip.
int offlineMode(const gsdf::JsonValue& th) {
  const double eps = gsdftest::threshold(th, "float_rel_eps");
  const double A = gsdftest::dbToLin(gsdftest::thresholdList(th, "levels_dbfs").back());  // 0 dBFS
  const std::vector<float> ctl = {0.0f, 100.0f, 20.0f, 0.0f};              // gain, mix 100 %, drive 20, duck 0 %
  const std::vector<ParamEvent> ev = {{0, kGain, 0.0}, {0, kMix, 100.0}, {0, kDrive, 20.0}};
  for (double rate : gsdftest::thresholdList(th, "rates_hz"))
    for (double blk : gsdftest::thresholdList(th, "block_sizes")) {
      const uint32_t block = (uint32_t) blk;
      const size_t total = (size_t) std::llround(0.5 * rate);
      Vec x = gsdftest::tone(total, gsdftest::threshold(th, "tone_hz"), rate, A);
      const std::string t = tag(rate, blk);
      const Rendered live = renderHost(rate, block, x, x, ev, false);
      const Rendered off = renderHost(rate, block, x, x, ev, true);
      const Rendered refLive = renderChain(rate, block, false, x, x, ctl);
      const Rendered refOff = renderChain(rate, block, true, x, x, ctl);
      check(live.ok && off.ok && refLive.ok && refOff.ok, t + ": the four renders ran");
      if (!(live.ok && off.ok && refLive.ok && refOff.ok)) continue;
      check(relDiff(live, refLive) <= eps, t + ": live render differs from the reference chain's live render by " + std::to_string(relDiff(live, refLive)));
      check(relDiff(off, refOff) <= eps, t + ": offline render differs from the reference chain's offline render by " + std::to_string(relDiff(off, refOff)));
      check(relDiff(live, off) > eps, t + ": live and offline renders must differ");
      check(live.latency == off.latency, t + ": latency differs between live and offline");
      // The impulse, in both qualities, lands on sample 0 after compensation.
      {
        Vec il, ir;
        const size_t P = settleSamples(th, rate);
        impulse(P + 512, P, gsdftest::dbToLin(gsdftest::thresholdList(th, "levels_dbfs")[0]), il, ir);
        for (bool offline : {false, true}) {
          const Rendered o = renderHost(rate, block, il, ir, ev, offline);
          bool unique = false;
          const size_t at = o.ok ? argmaxAbs(o.l, &unique) : 0;
          check(o.ok && unique && at == P + o.latency,
                t + (offline ? ", offline" : ", live") + ": impulse peak at " + std::to_string((long) at - (long) P) +
                    ", reported latency " + std::to_string(o.latency));
        }
      }
      // A flip to offline in the middle of the render, while processing: no step beyond the larger of
      // the two renders' own largest steps.
      const Rendered flip = renderHost(rate, block, x, x, ev, false, (long) (total / 2));
      check(flip.ok, t + ": flip render ran");
      if (!flip.ok) continue;
      const double bound = std::max({maxStep(live.l), maxStep(off.l), maxStep(live.r), maxStep(off.r)}) * (1.0 + eps);
      const double got = std::max(maxStep(flip.l), maxStep(flip.r));
      check(got <= bound, t + ": flip step " + std::to_string(got) + " above bound " + std::to_string(bound));
      check(relDiff(flip, off) > 0 && relDiff(flip, live) > 0, t + ": the flip render must differ from both pure renders");
      check(flip.latency == live.latency, t + ": latency moved on the flip");
    }
  return gFails ? 1 : 0;
}

// A tone at `lv` dBFS, both channels the same; the burst-train key (duck_burst.h, `bursts` bursts).
struct Scene {
  Vec x, key;
  double amp;
};
Scene sceneFor(const gsdf::JsonValue& th, double rate, double lv, double seconds, size_t bursts) {
  Scene sc;
  const size_t n = (size_t) std::ceil(seconds * rate);
  sc.amp = gsdftest::dbToLin(lv);
  sc.x = gsdftest::tone(n, gsdftest::threshold(th, "tone_hz"), rate, sc.amp);
  sc.key = gsdftest::burstKey(n, rate, gsdftest::threshold(th, "tone_hz"), bursts);
  return sc;
}

// ---- REQ-22: mono and stereo. The host picks the layout; the latency and the sound agree.
int layoutsMode(const gsdf::JsonValue& th) {
  const double eps = gsdftest::threshold(th, "float_rel_eps");
  {
    ClapTestHost h;
    check(h.open(), "the plugin opens");
    check(!h.selectChannels(3), "a 3-channel layout is refused (outside the declared 1..2)");
    check(h.selectChannels(1) && h.selectChannels(2), "mono and stereo layouts are accepted");
    h.close();
  }
  for (double rate : gsdftest::thresholdList(th, "rates_hz"))
    for (double blk : gsdftest::thresholdList(th, "block_sizes")) {
      const uint32_t block = (uint32_t) blk;
      // The impulse: both paths heard (mix 50 %), the shaper at drive 1 and -40 dBFS in its small-signal region.
      for (uint32_t ch : {1u, 2u}) {
        const size_t P = settleSamples(th, rate);
        Vec l, r;
        impulse(P + 512, P, gsdftest::dbToLin(gsdftest::thresholdList(th, "levels_dbfs")[0]), l, r);
        const Rendered o = renderHost(rate, block, l, r, {{0, kMix, 50.0}, {0, kDrive, 1.0}}, false, -1, ch);
        const std::string t = tag(rate, blk, std::to_string(ch) + " ch");
        check(o.ok, t + ": render ran");
        if (!o.ok) continue;
        check((int) o.latency == shapeLatency(rate, block), t + ": reported latency " + std::to_string(o.latency));
        for (const Vec* y : {&o.l, &o.r}) {
          if (ch == 1 && y == &o.r) continue;
          bool unique = false;
          const size_t at = argmaxAbs(*y, &unique);
          check(unique && at == P + o.latency, t + ": impulse peak at " + std::to_string((long) at - (long) P) + ", reported latency " + std::to_string(o.latency));
        }
      }
      // The tone at each level: mono equals the stereo render's left channel.
      for (double lv : gsdftest::thresholdList(th, "levels_dbfs")) {
        const Scene sc = sceneFor(th, rate, lv, 0.25, 0);
        const std::vector<ParamEvent> ev = {{0, kMix, 50.0}};  // both paths heard, the saturator at its default drive
        const Rendered mono = renderHost(rate, block, sc.x, sc.x, ev, false, -1, 1);
        const Rendered st = renderHost(rate, block, sc.x, sc.x, ev, false, -1, 2);
        const std::string t = tag(rate, blk, std::to_string((int) lv) + " dBFS");
        check(mono.ok && st.ok, t + ": renders ran");
        if (!(mono.ok && st.ok)) continue;
        const double peak = maxAbs(st.l);
        double worst = 0, lr = 0;
        for (size_t i = 0; i < st.l.size(); ++i) {
          worst = std::max(worst, std::fabs((double) mono.l[i] - st.l[i]));
          lr = std::max(lr, std::fabs((double) st.l[i] - st.r[i]));
        }
        check(peak > 0 && worst <= eps * peak, t + ": mono differs from stereo-left by " + std::to_string(worst / peak) + " of peak (limit " + std::to_string(eps) + ")");
        check(lr <= eps * peak, t + ": the stereo render's channels differ for identical inputs");
      }
    }
  return gFails ? 1 : 0;
}

// The first dip of each burst after the host's compensation, against the bound derived in
// tests/helpers/duck_burst.h. Returns false (and says why through check) when a burst is outside it.
// `slack`: the samples the bound allows beyond the double-precision reference (see golden.cpp).
constexpr size_t kDipSlack = 2;
void checkDips(const gsdf::JsonValue& th, const std::string& t, double rate, const Scene& sc, const Rendered& o, uint32_t ch, bool print) {
  using namespace gsdftest;
  const size_t N = sc.x.size(), L = o.latency;
  const double tolDb = gsdftest::threshold(th, "level_tol_db");
  Vec shifted(N - L);
  for (size_t i = 0; i + L < N; ++i) shifted[i] = o.l[i + L];
  const Vec in(sc.x.begin(), sc.x.begin() + (long) (N - L));
  const auto g = gainOf(in, shifted, sc.amp);
  // Duck 100 %: the control event lands in the first block, so the amount rises from the control's default (0)
  // along the ducker's 12 ms smoother.
  const auto ref = referenceDuck(sc.key, rate, 1.0, kDuckAttackMs, kDuckReleaseMs, 0.0);
  const auto on = burstOnsets(N, rate, 2);
  for (size_t i = 0; i < on[0]; ++i)
    if (!std::isnan(g[i]) && std::fabs(20.0 * std::log10(g[i])) > tolDb) { check(false, t + ": touched before the first burst at " + std::to_string(i)); break; }
  const size_t lead = burstSamples(0.1, rate);
  for (size_t k = 0; k < on.size(); ++k) {
    const size_t from = k == 0 ? 0 : on[k] - lead;
    const size_t m = measuredDip(g, from), refc = firstDip(ref, from);
    check(m < g.size(), t + ": burst " + std::to_string(k) + " never dips");
    if (m >= g.size()) continue;
    check(m >= on[k], t + ": burst " + std::to_string(k) + " dips " + std::to_string(on[k] - m) + " samples before it starts");
    check(m <= refc + kDipSlack, t + ": burst " + std::to_string(k) + " dips late: " + std::to_string((long) m - (long) on[k]) + " samples after it starts, bound " + std::to_string((long) (refc + kDipSlack) - (long) on[k]));
    if (print) std::printf("sidechain %s %u ch burst %zu: dip %ld samples after the onset (bound %ld)\n", t.c_str(), ch, k, (long) m - (long) on[k], (long) (refc + kDipSlack) - (long) on[k]);
  }
}

// ---- REQ-23: a Sidechain input that ducks the sound in time, after latency compensation.
int sidechainMode(const gsdf::JsonValue& th) {
  for (double rate : gsdftest::thresholdList(th, "rates_hz"))
    for (double blk : gsdftest::thresholdList(th, "block_sizes")) {
      const uint32_t block = (uint32_t) blk;
      {
        ClapTestHost h;
        check(h.open(), "the plugin opens");
        check(h.inputPorts() == 2, "the plugin has 2 input ports, has " + std::to_string(h.inputPorts()));
        clap_audio_port_info_t main{}, sc{};
        check(h.inputPortInfo(0, &main) && (main.flags & CLAP_AUDIO_PORT_IS_MAIN), "input port 0 is the main port");
        check(h.inputPortInfo(1, &sc) && sc.channel_count == 2 && !(sc.flags & CLAP_AUDIO_PORT_IS_MAIN) && std::string(sc.name) == "Sidechain",
              "input port 1 is a 2-channel Sidechain, not main");
        h.close();
      }
      for (uint32_t ch : {1u, 2u})
        for (double lv : gsdftest::thresholdList(th, "levels_dbfs")) {
          const Scene sc = sceneFor(th, rate, lv, gsdftest::kBurstFirstS + gsdftest::kBurstPeriodS + gsdftest::kBurstOnS + 0.2, 2);
          const Rendered o = renderHost(rate, block, sc.x, sc.x, {{0, kMix, 0.0}, {0, kDuck, 100.0}}, false, -1, ch, &sc.key);
          const std::string t = tag(rate, blk, std::to_string((int) lv) + " dBFS");
          check(o.ok, t + ": render ran");
          if (o.ok) checkDips(th, t, rate, sc, o, ch, lv == 0.0 && (blk == 1 || blk == 37));
        }
    }
  return gFails ? 1 : 0;
}

// ---- Nothing routed, a silent key, or Duck 0 %: the sound is the saturator's own, bit for bit.
int sidechainUnpluggedMode(const gsdf::JsonValue& th) {
  for (double rate : gsdftest::thresholdList(th, "rates_hz"))
    for (double blk : gsdftest::thresholdList(th, "block_sizes")) {
      const uint32_t block = (uint32_t) blk;
      for (uint32_t ch : {1u, 2u})
        for (double lv : gsdftest::thresholdList(th, "levels_dbfs")) {
          const Scene sc = sceneFor(th, rate, lv, 0.6, 2);
          const Vec zeros(sc.x.size(), 0.0f);
          const std::vector<ParamEvent> base = {{0, kGain, -3.0}, {0, kMix, 50.0}, {0, kDrive, 8.0}};
          auto with = [&](double duck) { auto e = base; e.push_back({0, kDuck, duck}); return e; };
          const std::string t = tag(rate, blk, std::to_string(ch) + " ch, " + std::to_string((int) lv) + " dBFS");
          const Rendered unrouted = renderHost(rate, block, sc.x, sc.x, with(100.0), false, -1, ch, nullptr);
          const Rendered silent = renderHost(rate, block, sc.x, sc.x, with(100.0), false, -1, ch, &zeros);
          const Rendered off = renderHost(rate, block, sc.x, sc.x, with(0.0), false, -1, ch, nullptr);
          const Rendered offLoud = renderHost(rate, block, sc.x, sc.x, with(0.0), false, -1, ch, &sc.key);
          const Rendered keyed = renderHost(rate, block, sc.x, sc.x, with(100.0), false, -1, ch, &sc.key);
          check(unrouted.ok && silent.ok && off.ok && offLoud.ok && keyed.ok, t + ": renders ran");
          if (!(unrouted.ok && silent.ok && off.ok && offLoud.ok && keyed.ok)) continue;
          // The reference: the same plugin with the sidechain port fed exact silence.
          check(unrouted.l == silent.l && unrouted.r == silent.r, t + ": a key routed but silent differs from nothing routed");
          check(unrouted.l == off.l && unrouted.r == off.r, t + ": Duck 0 % differs from Duck 100 % with nothing routed");
          check(unrouted.l == offLoud.l && unrouted.r == offLoud.r, t + ": Duck 0 % with a loud key differs");
          check(unrouted.l != keyed.l, t + ": a loud key at Duck 100 % must change the sound (the check can fail)");
          // And the saturator on its own (no ducker stage at all, as before the duck existed): Duck 0 % or nothing
          // routed leaves the sound untouched, bit for bit, at the same latency.
          const Rendered ref = renderChain(rate, block, false, sc.x, sc.x, {-3.0f, 50.0f, 8.0f, 0.0f}, ch, nullptr, false);
          check(unrouted.latency == ref.latency, t + ": latency " + std::to_string(unrouted.latency) + " vs the saturator alone's " + std::to_string(ref.latency));
          check(unrouted.l == ref.l && (ch == 1 || unrouted.r == ref.r), t + ": differs from the saturator alone by " + std::to_string(relDiff(unrouted, ref)));
        }
    }
  return gFails ? 1 : 0;
}

// Mono float32 WAV, for listening.
bool writeWav(const std::filesystem::path& path, const Vec& x, double rate) {
  std::FILE* f = std::fopen(path.string().c_str(), "wb");
  if (!f) return false;
  auto u32 = [&](uint32_t v) { std::fwrite(&v, 4, 1, f); };
  auto u16 = [&](uint16_t v) { std::fwrite(&v, 2, 1, f); };
  const uint32_t bytes = (uint32_t) (x.size() * 4);
  std::fwrite("RIFF", 1, 4, f); u32(36 + bytes); std::fwrite("WAVEfmt ", 1, 8, f);
  u32(16); u16(3); u16(1); u32((uint32_t) rate); u32((uint32_t) rate * 4); u16(4); u16(32);  // IEEE float, mono
  std::fwrite("data", 1, 4, f); u32(bytes);
  std::fwrite(x.data(), 4, x.size(), f);
  return std::fclose(f) == 0;
}

// Not a ctest: `plugin_test listen-duck thresholds.json <out dir>`. A 997 Hz tone at -18 dBFS on main, the
// burst train (three bursts) on the key, Duck at 0, 50 and 100 %, written as duck_<rate>_<amount>.wav with
// the plugin's latency taken off the front.
int listenDuckMode(const gsdf::JsonValue& th, const std::string& dir) {
  std::filesystem::create_directories(dir);
  for (double rate : {44100.0, 48000.0, 96000.0}) {
    const Scene sc = sceneFor(th, rate, -18.0, 1.8, 3);
    for (double amount : {0.0, 50.0, 100.0}) {
      const Rendered o = renderHost(rate, 512, sc.x, sc.x, {{0, kMix, 0.0}, {0, kDuck, amount}}, false, -1, 1, &sc.key);
      check(o.ok, "listen render ran");
      if (!o.ok) continue;
      Vec y(o.l.begin() + o.latency, o.l.end());
      const auto path = std::filesystem::path(dir) / ("duck_" + std::to_string((int) rate) + "_" + std::to_string((int) amount) + ".wav");
      check(writeWav(path, y, rate), "wrote " + path.string());
      std::printf("wrote %s (peak %.4f)\n", path.string().c_str(), maxAbs(y));
    }
  }
  return gFails ? 1 : 0;
}

// ---- REQ-21 (the real plugin): the free default says Licensed once the background check answers.
int licenseFreeMode() {
  ClapTestHost host;
  check(host.open(), "plugin opens");
  auto& cache = gsdf::LicenseCache::get();
  // Bounded wait for the background thread: 5 s is far above a thread start and a function that returns a constant.
  const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(5);
  while (cache.status() == gsdf::LicenseStatus::Unknown && std::chrono::steady_clock::now() < until)
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  check(cache.status() == gsdf::LicenseStatus::Licensed, "the free licence reads Licensed");
  check(cache.howToFix().empty(), "the free licence has nothing to say");
  host.close();
  return gFails ? 1 : 0;
}

}  // namespace

int main(int argc, char** argv) {
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  if (argc < 3) { std::fprintf(stderr, "usage: plugin_test <mode> thresholds.json [out dir]\n"); return 2; }
  const std::string mode = argv[1];
  const gsdf::JsonValue th = gsdftest::loadThresholds(argv[2]);
  int rc;
  if (mode == "latency") rc = latencyMode(th);
  else if (mode == "blend") rc = blendMode(th);
  else if (mode == "offline") rc = offlineMode(th);
    else if (mode == "license-free") rc = licenseFreeMode();
  else if (mode == "listen-duck" && argc > 3) rc = listenDuckMode(th, argv[3]);
  else if (mode == "layouts") rc = layoutsMode(th);
  else if (mode == "sidechain") rc = sidechainMode(th);
  else if (mode == "sidechain_unplugged") rc = sidechainUnpluggedMode(th);
  else { std::fprintf(stderr, "unknown mode\n"); return 2; }
  std::printf("%s %s (%d failures)\n", mode.c_str(), rc ? "FAILED" : "PASSED", gFails);
  return rc;
}
