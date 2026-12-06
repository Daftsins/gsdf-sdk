// GSDF Bench through the real CLAP wrapper (plans 02-03, 03-02): what it promises, one mode per ctest.
//
//   bench_test <mode> <thresholds.json> <fixtures dir>
//     passthrough     nothing open: output == input bit for bit, every rate, block, level, width, key routed or not
//     open            test_chain.gsdf (format 1) opened before activate: its graph, the input delayed 28 samples
//                     exactly; latency 28
//     setting         a setting moved between two blocks: identical before, the next block's first sample differs
//     click           one graph edit while playing (a gain inserted after the saturator, the mix rewired past the
//                     gain to the ducker, the saturator bypassed): finite, no DC, every step inside the crossover's
//                     bound
//     click_selftest  the hard cut passed as that edit: must print FAIL (rule 8)
//     refuse          a file naming an unknown block is refused by name; the sound stays bit for bit
//     wire_refuse     a loop, a wire twice, a wire into in: refused naming it, model and sound bit for bit unchanged
//     bypass          the saturator bypassed: latency still 28, the output the input through the mix at its
//                     setting with its wet path the input delayed 28
//     latency         28 with test_chain, 0 after the saturator is removed and the host restarts
//     session         an edited graph saved with the session renders bit for bit as the same graph opened fresh
//     session_format1 a session whose bench.chain is format-1 text (test_chain.gsdf) plays as open expects
//     saveas          save as writes the graph bit for bit and carries the companion byte for byte; save writes
//                     back; a folder that is not there is refused and nothing is written
//     format1_save    every fixtures/format1/*.gsdf saved as: the file is format 2 and reopened renders bit for bit
//                     as the format-1 file did
//     map_save        with_notes.gsdf, two nodes moved and the view set, saved as: the companion holds the positions
//                     and the view, its other sections as they were (as JSON, and byte for byte with the map taken
//                     out), the .gsdf no position; reopened, the same positions and view
//     map_layout      format1/test_current.gsdf with no companion: laid out, x strictly increasing along every wire,
//                     no two boxes overlapping, and GSDF Test's graph fits the map's design size
//     map_session     positions and view survive the session; an older session without bench.map is laid out
//     map_bad_companion  a companion that is not JSON: byte for byte the same after save and save as, and the
//                     refusal names it
//     map_renamed     a format-1 file with a block "out" and a note on it: after save the note is under out_2
//
// Rates, blocks, levels, the tone and the tolerance come from tests/thresholds.json.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

// Included, not linked beside, so the SDK's own wrapper code is the code under test.
#include "../../../../tools/bench/plugin.cpp"

#include <gsdf/testing/clap_test_host.h>
#include <gsdf/testing/scratch_dir.h>
#include "tests/thresholds_read.h"
#include "tests/helpers/duck_burst.h"
#include "tests/helpers/render_blocks.h"

namespace {

namespace fs = std::filesystem;
using gsdf::testing::ClapTestHost;
using Vec = std::vector<float>;

int g_fail = 0;
void check(bool ok, const std::string& what) {
  if (ok) return;
  ++g_fail;
  if (g_fail <= 40) std::printf("FAIL %s\n", what.c_str());
}

std::string g_fixtures;
std::string fixture(const char* name) { return (fs::path(g_fixtures) / name).string(); }

GsdfDsp& dspOf(ClapTestHost& h) { return gsdf::clapwrap::self(h.plugin())->dsp; }

std::string tag(double rate, uint32_t block, const std::string& more = "") {
  return std::to_string((int) rate) + " Hz, block " + std::to_string(block) + (more.empty() ? "" : ", " + more);
}

struct Out {
  Vec l, r;
  uint32_t latency = 0;
  bool ok = false;
};

// Main-thread work on the plugin before activate, and before the block that begins at sample `pos`.
using Before = std::function<bool(ClapTestHost&, GsdfDsp&)>;
using Each = std::function<bool(GsdfDsp&, size_t pos)>;

// `x` (left) and `xr` (right) through the plugin, `channels` wide, in blocks of `block`; `key` on the sidechain port
// (null: nothing routed). The main thread collects after every block, as the editor's clock does.
Out render(double rate, uint32_t block, uint32_t channels, const Vec& x, const Vec& xr, const Vec* key,
           const Before& before, const Each& each = nullptr) {
  Out res;
  ClapTestHost h;
  if (!h.open() || !h.selectChannels(channels)) return res;
  if (before && !before(h, dspOf(h))) return res;
  if (!h.activate(rate, 1, block) || !h.startProcessing()) return res;
  res.latency = h.latency();
  Vec bl(block), br(block), ol(block), orr(block), kb(block);
  float* in[2] = {bl.data(), br.data()};
  float* out[2] = {ol.data(), orr.data()};
  const float* kp[2] = {kb.data(), kb.data()};
  res.l.assign(x.size(), 0.0f);
  res.r.assign(x.size(), 0.0f);
  for (size_t pos = 0; pos < x.size(); pos += block) {
    const uint32_t n = (uint32_t) std::min<size_t>(block, x.size() - pos);
    std::copy(x.begin() + (long) pos, x.begin() + (long) (pos + n), bl.begin());
    std::copy(xr.begin() + (long) pos, xr.begin() + (long) (pos + n), br.begin());
    if (key) std::copy(key->begin() + (long) pos, key->begin() + (long) (pos + n), kb.begin());
    if (each && !each(dspOf(h), pos)) return res;
    if (!h.process(in, out, channels, n, nullptr, 0, key ? kp : nullptr, key ? 2u : 0u)) return res;
    std::copy(ol.begin(), ol.begin() + n, res.l.begin() + (long) pos);
    if (channels > 1) std::copy(orr.begin(), orr.begin() + n, res.r.begin() + (long) pos);
    dspOf(h).collect();
  }
  h.stopProcessing();
  h.close();
  res.ok = true;
  return res;
}

Before opening(const std::string& path) {
  return [path](ClapTestHost&, GsdfDsp& d) {
    const std::string why = d.openFile(path);
    if (!why.empty()) std::printf("open %s refused: %s\n", path.c_str(), why.c_str());
    return why.empty();
  };
}

bool sameBits(const Vec& a, const Vec& b) {
  return a.size() == b.size() && std::memcmp(a.data(), b.data(), a.size() * sizeof(float)) == 0;
}
bool sameBits(const Out& a, const Out& b) { return sameBits(a.l, b.l) && sameBits(a.r, b.r); }

// The first block start at or after 0.25 s, wherever this host's blocks fall (preset_click's change point).
size_t changePoint(double rate, uint32_t block) { return (size_t) std::ceil(0.25 * rate / block) * block; }

// The tone at `level` dBFS for `seconds`, left; the right channel the same tone at the opposite sign, so the two
// channels are told apart.
struct Stim {
  Vec l, r, key;
};
Stim stimulus(const gsdf::JsonValue& th, double rate, double level, double seconds) {
  Stim s;
  const size_t n = (size_t) std::llround(seconds * rate);
  s.l = gsdftest::tone(n, gsdftest::threshold(th, "tone_hz"), rate, gsdftest::dbToLin(level));
  s.r = s.l;
  for (float& v : s.r) v = -v;
  s.key = gsdftest::burstKey(n, rate, gsdftest::threshold(th, "tone_hz"));
  return s;
}

// ── passthrough ────────────────────────────────────────────────────────────────────────────────────────────────
int passthroughMode(const gsdf::JsonValue& th) {
  int renders = 0;
  for (double rate : gsdftest::thresholdList(th, "rates_hz"))
    for (double blockD : gsdftest::thresholdList(th, "block_sizes"))
      for (double level : gsdftest::thresholdList(th, "levels_dbfs"))
        for (uint32_t ch = 1; ch <= 2; ++ch)
          for (int keyed = 0; keyed < 2; ++keyed) {
            const uint32_t block = (uint32_t) blockD;
            const Stim s = stimulus(th, rate, level, 0.25);
            const Out o = render(rate, block, ch, s.l, s.r, keyed ? &s.key : nullptr, nullptr);
            const std::string t = tag(rate, block, std::to_string((int) level) + " dBFS, " + std::to_string(ch) +
                                                       " ch, key " + (keyed ? "routed" : "not routed"));
            check(o.ok, t + ": the render ran");
            if (!o.ok) continue;
            check(sameBits(o.l, s.l), t + ": left is not the input bit for bit");
            if (ch > 1) check(sameBits(o.r, s.r), t + ": right is not the input bit for bit");
            check(o.latency == 0, t + ": latency " + std::to_string(o.latency) + " with nothing open");
            ++renders;
          }
  std::printf("%d renders with nothing open, each output the input bit for bit, latency 0\n", renders);
  return g_fail ? 1 : 0;
}

// ── open ───────────────────────────────────────────────────────────────────────────────────────────────────────
// test_chain.gsdf at GSDF Test's control defaults is a 28-sample delay: the wet fader at mix 0 is at -60 dB, the
// silent end (0), the dry fader at 0 dB (1) delays the input by the saturator's latency, gain 0 dB is 1, a duck of
// 0 % is unity.
constexpr size_t kDelay = 28;  // OversampledTanhSaturator::latencySamples(), the mix's wet latency

// The format-1 test_chain.gsdf as the Bench holds it: its graph, the wet chain's saturator listed first.
bool isTestChainGraph(const GsdfDsp& d) {
  std::string blocks, wires;
  for (const gsdf::ChainBlock& b : d.model().blocks) blocks += (blocks.empty() ? "" : " ") + b.id + ":" + b.block;
  for (const gsdf::ChainWire& w : d.model().wires) wires += (wires.empty() ? "" : ", ") + w.from + ">" + w.to;
  const bool ok = d.model().format == 2 &&
                  blocks == "tanh_saturator:tanh_saturator parallel:dry_wet gain:gain ducker:ducker" &&
                  wires == "in>tanh_saturator, tanh_saturator>parallel.wet, in>parallel.dry, parallel>gain, "
                           "gain>ducker, in.sidechain>ducker.key, ducker>out";
  if (!ok) std::printf("the graph held: %s; %s\n", blocks.c_str(), wires.c_str());
  return ok;
}

// `o` is the stimulus delayed kDelay samples exactly, its latency kDelay.
void expectDelayed(const Out& o, const Stim& s, const std::string& t) {
  Vec wl(s.l.size(), 0.0f), wr(s.r.size(), 0.0f);
  for (size_t i = kDelay; i < s.l.size(); ++i) wl[i] = s.l[i - kDelay], wr[i] = s.r[i - kDelay];
  // Equal sample for sample (==): dry + 0 x wet turns the right channel's -0.0 at its start into +0.0, the one place
  // the bits differ and the value does not.
  check(o.l == wl && o.r == wr, t + ": not the input delayed 28 samples exactly");
  check(o.latency == kDelay, t + ": latency " + std::to_string(o.latency));
}

int openMode(const gsdf::JsonValue& th) {
  int renders = 0;
  for (double rate : gsdftest::thresholdList(th, "rates_hz"))
    for (double blockD : gsdftest::thresholdList(th, "block_sizes"))
      for (double level : gsdftest::thresholdList(th, "levels_dbfs")) {
        const uint32_t block = (uint32_t) blockD;
        const Stim s = stimulus(th, rate, level, 0.25);
        bool graph = false;
        const Out o = render(rate, block, 2, s.l, s.r, &s.key, [&](ClapTestHost& h, GsdfDsp& d) {
          return opening(fixture("test_chain.gsdf"))(h, d) && (graph = isTestChainGraph(d));
        });
        const std::string t = tag(rate, block, std::to_string((int) level) + " dBFS");
        check(o.ok && graph, t + ": the render ran on test_chain's graph");
        if (!o.ok) continue;
        expectDelayed(o, s, t);
        ++renders;
      }
  std::printf("%d renders of test_chain.gsdf, each the input delayed 28 samples exactly, latency 28\n", renders);
  return g_fail ? 1 : 0;
}

// ── setting ────────────────────────────────────────────────────────────────────────────────────────────────────
int settingMode(const gsdf::JsonValue& th) {
  int cases = 0;
  const double level = gsdftest::thresholdList(th, "levels_dbfs")[1];  // -18 dBFS, the line-up level
  for (double rate : gsdftest::thresholdList(th, "rates_hz"))
    for (double blockD : gsdftest::thresholdList(th, "block_sizes")) {
      const uint32_t block = (uint32_t) blockD;
      const Stim s = stimulus(th, rate, level, 0.5);
      const size_t at = changePoint(rate, block);
      const Out steady = render(rate, block, 2, s.l, s.r, &s.key, opening(fixture("moved.gsdf")));
      bool set = false;
      const Out moved = render(rate, block, 2, s.l, s.r, &s.key, opening(fixture("moved.gsdf")),
                               [&](GsdfDsp& d, size_t pos) {
                                 if (pos == at) set = d.setSetting("gain", 0, -6.0f);
                                 return true;
                               });
      const std::string t = tag(rate, block);
      check(steady.ok && moved.ok && set && at < s.l.size(), t + ": the renders ran and the setting was taken");
      if (!(steady.ok && moved.ok && set)) continue;
      const bool before = std::memcmp(steady.l.data(), moved.l.data(), at * sizeof(float)) == 0 &&
                          std::memcmp(steady.r.data(), moved.r.data(), at * sizeof(float)) == 0;
      check(before, t + ": the sound changed before the setting was moved");
      check(steady.l[at] != moved.l[at] && steady.r[at] != moved.r[at],
            t + ": the first sample after the setting is unchanged (" + std::to_string(steady.l[at]) + ")");
      if (cases == 0)
        std::printf("%s: samples 0..%zu identical, sample %zu %.9g -> %.9g\n", t.c_str(), at - 1, at, steady.l[at],
                    moved.l[at]);
      ++cases;
    }
  std::printf("%d cases: a gain moved to -6 dB is heard from the next block's first sample, nothing before\n", cases);
  return g_fail ? 1 : 0;
}

// ── click ──────────────────────────────────────────────────────────────────────────────────────────────────────
double largestStep(const Vec& x) {
  double m = 0.0;
  for (size_t i = 1; i < x.size(); ++i) m = std::max(m, std::fabs((double) x[i] - (double) x[i - 1]));
  return m;
}
double peak(const Vec& x) {
  double m = 0.0;
  for (float v : x) m = std::max(m, (double) std::fabs(v));
  return m;
}
bool finite(const Vec& x) {
  for (float v : x)
    if (!std::isfinite(v)) return false;
  return true;
}

// The one edit, on moved.gsdf's graph (its ids: tanh_saturator the drive, parallel the mix, gain, ducker the duck): a
// gain inserted after the saturator, the mix taken off the gain and wired to the ducker, the saturator bypassed.
bool edit(GsdfDsp& d) {
  return d.insertAfter("gain", "tanh_saturator") == "gain_2" && d.disconnect("parallel", "gain") &&
         d.connect("parallel", "ducker").empty() && d.setBypass("tanh_saturator", true);
}

int clickMode(const gsdf::JsonValue& th, bool selftest) {
  const double eps = gsdftest::threshold(th, "float_rel_eps");
  const double toneHz = gsdftest::threshold(th, "tone_hz");
  double minMargin = 1e9, maxMargin = -1e9;
  int cases = 0;
  for (double rate : gsdftest::thresholdList(th, "rates_hz"))
    for (double blockD : gsdftest::thresholdList(th, "block_sizes"))
      for (double level : gsdftest::thresholdList(th, "levels_dbfs")) {
        const uint32_t block = (uint32_t) blockD;
        const Stim s = stimulus(th, rate, level, 0.5);
        const size_t total = s.l.size(), at = changePoint(rate, block);
        const std::string t = tag(rate, block, std::to_string((int) level) + " dBFS");
        // A: moved.gsdf throughout. B: the edited chain throughout (the edit made before activate is adopted with
        // no crossover). P: A, and the edit before the block at `at`. No key: the crossover is what is judged.
        const Out A = render(rate, block, 2, s.l, s.r, nullptr, opening(fixture("moved.gsdf")));
        const Out B = render(rate, block, 2, s.l, s.r, nullptr, [](ClapTestHost& h, GsdfDsp& d) {
          return opening(fixture("moved.gsdf"))(h, d) && edit(d);
        });
        bool edited = false;
        Out P = render(rate, block, 2, s.l, s.r, nullptr, opening(fixture("moved.gsdf")), [&](GsdfDsp& d, size_t pos) {
          if (pos == at) edited = edit(d);
          return true;
        });
        check(A.ok && B.ok && P.ok && edited && at < total, t + ": the renders ran and the edit was taken");
        if (!(A.ok && B.ok && P.ok && edited)) continue;
        if (selftest) {  // rule 8: the hard cut at the same sample must break the bound
          P.l.assign(A.l.begin(), A.l.begin() + (long) at);
          P.l.insert(P.l.end(), B.l.begin() + (long) at, B.l.end());
          P.r.assign(A.r.begin(), A.r.begin() + (long) at);
          P.r.insert(P.r.end(), B.r.begin() + (long) at, B.r.end());
        }
        // y = (1-g) a + g b over N = 10 ms: each step is a weighted step of a or b plus (b - a)/N, and |b - a| is at
        // most the two peaks (live_chain_test's bound).
        const long n = std::max(1L, std::lround(rate * 0.010));  // 10 ms, gsdf::GainT's ramp (thresholds ramp_ms)
        for (int c = 0; c < 2; ++c) {
          const Vec& a = c ? A.r : A.l;
          const Vec& b = c ? B.r : B.l;
          const Vec& y = c ? P.r : P.l;
          const double bound = (std::max(largestStep(a), largestStep(b)) + (peak(a) + peak(b)) / (double) n) *
                               (1.0 + eps);
          const double step = largestStep(y);
          check(finite(y), t + ": a NaN or Inf");
          check(step <= bound, t + ", ch " + std::to_string(c) + ": the edit stepped " + std::to_string(step) +
                                   ", over the bound " + std::to_string(bound));
          minMargin = std::min(minMargin, bound - step);
          maxMargin = std::max(maxMargin, bound - step);
          // The settled sound: the last whole number of tone cycles within 0.1 s has no DC (preset_click's rule: a
          // window off by up to a sample from whole cycles leaves a mean of at most peak / window).
          const size_t win = (size_t) std::llround(std::floor(0.1 * toneHz) * rate / toneHz);
          double sum = 0.0, pk = 0.0;
          for (size_t i = total - win; i < total; ++i) sum += y[i], pk = std::max(pk, (double) std::fabs(y[i]));
          check(pk > 0.0, t + ": the settled sound is silent");
          check(std::fabs(sum / (double) win) <= pk / (double) win, t + ": DC " + std::to_string(sum / (double) win));
        }
        ++cases;
      }
  std::printf("%d cases: largest step inside the crossover's bound, margins %.6g..%.6g\n", cases, minMargin, maxMargin);
  return g_fail ? 1 : 0;
}

// ── refuse ─────────────────────────────────────────────────────────────────────────────────────────────────────
int refuseMode(const gsdf::JsonValue& th) {
  int cases = 0;
  std::string said;
  const double level = gsdftest::thresholdList(th, "levels_dbfs")[1];
  for (double rate : gsdftest::thresholdList(th, "rates_hz"))
    for (double blockD : gsdftest::thresholdList(th, "block_sizes")) {
      const uint32_t block = (uint32_t) blockD;
      const Stim s = stimulus(th, rate, level, 0.5);
      const size_t at = changePoint(rate, block);
      const Out steady = render(rate, block, 2, s.l, s.r, &s.key, opening(fixture("test_chain.gsdf")));
      std::string why, kept;
      const Out tried = render(rate, block, 2, s.l, s.r, &s.key, opening(fixture("test_chain.gsdf")),
                               [&](GsdfDsp& d, size_t pos) {
                                 if (pos == at) {
                                   why = d.openFile(fixture("unknown_block.gsdf"));
                                   kept = d.refusal();
                                 }
                                 return true;
                               });
      const std::string t = tag(rate, block);
      check(steady.ok && tried.ok, t + ": the renders ran");
      check(why.find("nosuchblock") != std::string::npos, t + ": the refusal does not name nosuchblock: " + why);
      check(kept == why, t + ": the window is not shown the refusal");
      check(sameBits(steady, tried), t + ": the sound changed after a refused file");
      said = why;
      ++cases;
    }
  std::printf("%d cases, the sound bit for bit unchanged; refused with: %s\n", cases, said.c_str());
  return g_fail ? 1 : 0;
}

// ── wire_refuse ────────────────────────────────────────────────────────────────────────────────────────────────
// Each refused wire on moved.gsdf's graph while playing: the reason named, the same as wireProblem asked first, the
// model's text and the sound bit for bit as if nothing was tried.
int wireRefuseMode(const gsdf::JsonValue& th) {
  struct Tried {
    const char *from, *to, *words;
  };
  const Tried tries[] = {
      {"ducker", "tanh_saturator", "a loop: tanh_saturator → parallel → gain → ducker → tanh_saturator"},
      {"tanh_saturator", "parallel.wet", "the wire tanh_saturator → parallel.wet is there already"},
      {"gain", "in", "a wire cannot go into in: it is the graph's input"},
  };
  int cases = 0;
  const double level = gsdftest::thresholdList(th, "levels_dbfs")[1];
  for (double rate : gsdftest::thresholdList(th, "rates_hz"))
    for (double blockD : gsdftest::thresholdList(th, "block_sizes")) {
      const uint32_t block = (uint32_t) blockD;
      const Stim s = stimulus(th, rate, level, 0.5);
      const size_t at = changePoint(rate, block);
      const Out steady = render(rate, block, 2, s.l, s.r, &s.key, opening(fixture("moved.gsdf")));
      const std::string t = tag(rate, block);
      bool all = false;
      const Out tried = render(rate, block, 2, s.l, s.r, &s.key, opening(fixture("moved.gsdf")),
                               [&](GsdfDsp& d, size_t pos) {
                                 if (pos != at) return true;
                                 const std::string before = gsdf::chainText(d.model(), d.blockTypes());
                                 all = true;
                                 for (const Tried& w : tries) {
                                   const std::string asked = d.wireProblem(w.from, w.to);
                                   const std::string why = d.connect(w.from, w.to);
                                   const bool named = why == w.words && asked == why && d.refusal() == why;
                                   if (!named) std::printf("%s -> %s: \"%s\" (asked \"%s\"), wanted \"%s\"\n", w.from,
                                                           w.to, why.c_str(), asked.c_str(), w.words);
                                   if (cases == 0 && named) std::printf("refused %s -> %s: %s\n", w.from, w.to, why.c_str());
                                   all = all && named;
                                 }
                                 all = all && gsdf::chainText(d.model(), d.blockTypes()) == before;
                                 return true;
                               });
      check(steady.ok && tried.ok, t + ": the renders ran");
      check(all, t + ": a refused wire was not named in graphWireProblem's words, or it changed the model");
      check(sameBits(steady, tried), t + ": the sound changed after a refused wire");
      ++cases;
    }
  std::printf("%d cases: a loop, a wire twice and a wire into in refused by name, model and sound bit for bit "
              "unchanged\n", cases);
  return g_fail ? 1 : 0;
}

// ── bypass ─────────────────────────────────────────────────────────────────────────────────────────────────────
// test_chain.gsdf with its mix at 50 % and its saturator bypassed: the saturator passes its input on 28 samples late,
// so the latency stays 28 and the output is the mix's faders on the input (dry, delayed 28 by the mix itself after its
// fader) and the input delayed 28 (wet); the gain at 0 dB and the duck at 0 % are unity (open's rule).
int bypassMode(const gsdf::JsonValue& th) {
  constexpr float kMixPercent = 50.0f;  // the midpoint of the mix row, where both faders are audible
  int cases = 0;
  for (double rate : gsdftest::thresholdList(th, "rates_hz"))
    for (double blockD : gsdftest::thresholdList(th, "block_sizes"))
      for (double level : gsdftest::thresholdList(th, "levels_dbfs")) {
        const uint32_t block = (uint32_t) blockD;
        const Stim s = stimulus(th, rate, level, 0.25);
        const std::string t = tag(rate, block, std::to_string((int) level) + " dBFS");
        bool edited = false;
        const Out o = render(rate, block, 2, s.l, s.r, &s.key, [&](ClapTestHost& h, GsdfDsp& d) {
          edited = opening(fixture("test_chain.gsdf"))(h, d) && d.setSetting("parallel", 0, kMixPercent) &&
                   d.setBypass("tanh_saturator", true) && d.model().blocks[0].bypass;
          return edited;
        });
        check(o.ok && edited, t + ": the render ran with the saturator bypassed");
        if (!o.ok) continue;
        check(o.latency == kDelay, t + ": latency " + std::to_string(o.latency) + " with the saturator bypassed");
        // The oracle: gsdf::FaderDryWetMix at the mix's setting, its dry delay the saturator's 28, its wet input the
        // input delayed 28, in the host's blocks (the graph's slices: maximumBlockSize is the block).
        gsdf::ProcessSpec spec;
        spec.sampleRate = rate;
        spec.maximumBlockSize = block;
        spec.numChannels = 2;
        gsdf::FaderDryWetMix mix;
        mix.prepare(spec, kMixPercent, (int) kDelay);
        gsdf::IntegerDelayLine wetLine;
        wetLine.prepare(2, (int) kDelay);
        Vec yl(s.l), yr(s.r), wl(s.l), wr(s.r);
        for (size_t pos = 0; pos < yl.size(); pos += block) {
          const size_t n = std::min<size_t>(block, yl.size() - pos);
          float* dry[2] = {yl.data() + pos, yr.data() + pos};
          float* wet[2] = {wl.data() + pos, wr.data() + pos};
          gsdf::AudioBlock<float> d(dry, 2, n), w(wet, 2, n);
          wetLine.process(w, (int) kDelay);
          mix.process(d, w);
        }
        check(o.l == yl && o.r == yr, t + ": not the input through the mix at 50 % with its wet path delayed 28");
        ++cases;
      }
  std::printf("%d cases: the saturator bypassed, latency 28, the output the input through the mix exactly\n", cases);
  return g_fail ? 1 : 0;
}

// ── latency ────────────────────────────────────────────────────────────────────────────────────────────────────
int latencyMode(const gsdf::JsonValue& th) {
  int cases = 0;
  for (double rate : gsdftest::thresholdList(th, "rates_hz"))
    for (double blockD : gsdftest::thresholdList(th, "block_sizes")) {
      const uint32_t block = (uint32_t) blockD;
      const std::string t = tag(rate, block);
      ClapTestHost h;
      if (!h.open() || !opening(fixture("test_chain.gsdf"))(h, dspOf(h)) || !h.activate(rate, 1, block) ||
          !h.startProcessing()) {
        check(false, t + ": the host did not start");
        continue;
      }
      const uint32_t before = h.latency();
      Vec l(block, 0.0f), r(block, 0.0f), ol(block), orr(block);
      float* in[2] = {l.data(), r.data()};
      float* out[2] = {ol.data(), orr.data()};
      h.process(in, out, 2, block, nullptr, 0);
      const bool removed = dspOf(h).removeBlock("tanh_saturator");
      h.process(in, out, 2, block, nullptr, 0);  // the audio thread takes the new chain
      dspOf(h).collect();
      // The host's restart: the wrapper asked for one when the latency moved; the host deactivates and activates.
      h.stopProcessing();
      const bool again = h.activate(rate, 1, block) && h.startProcessing();
      const uint32_t after = h.latency();
      check(before == 28, t + ": latency " + std::to_string(before) + " with test_chain open, not 28");
      check(removed && again && after == 0, t + ": latency " + std::to_string(after) + " after the saturator went");
      h.stopProcessing();
      h.close();
      ++cases;
    }
  std::printf("%d cases: latency 28 with test_chain, 0 after removing the saturator and the restart\n", cases);
  return g_fail ? 1 : 0;
}

// ── session ────────────────────────────────────────────────────────────────────────────────────────────────────
int sessionMode(const gsdf::JsonValue& th) {
  const fs::path dir = gsdf::testing::makeScratchDir("gsdf_bench_session_");
  // The edit, and the session saved after it.
  std::vector<uint8_t> blob;
  std::string text, path;
  {
    ClapTestHost h;
    GsdfDsp* d = nullptr;
    // Graph edits: a gain inserted after the mix, the saturator bypassed, the ducker keyed from the saturator too
    // (two wires into its key), a setting moved.
    const bool ok = h.open() && opening(fixture("moved.gsdf"))(h, *(d = &dspOf(h))) &&
                    d->insertAfter("gain", "parallel") == "gain_2" && d->setBypass("tanh_saturator", true) &&
                    d->connect("tanh_saturator", "ducker.key").empty() && d->setSetting("gain", 0, -9.5f) &&
                    h.saveState(blob);
    check(ok, "the edit and the session save");
    if (!ok) return 1;
    text = gsdf::chainText(d->model(), d->blockTypes());
    path = d->path();
    h.close();
  }
  const std::string fresh = (dir / "edited.gsdf").string();
  {
    std::FILE* f = std::fopen(fresh.c_str(), "wb");
    if (f) std::fwrite(text.data(), 1, text.size(), f), std::fclose(f);
  }
  int cases = 0;
  const double level = gsdftest::thresholdList(th, "levels_dbfs")[1];
  for (double rate : gsdftest::thresholdList(th, "rates_hz"))
    for (double blockD : gsdftest::thresholdList(th, "block_sizes")) {
      const uint32_t block = (uint32_t) blockD;
      const Stim s = stimulus(th, rate, level, 0.5);
      std::string loadedText, loadedPath;
      const Out restored = render(rate, block, 2, s.l, s.r, &s.key, [&](ClapTestHost& h, GsdfDsp& d) {
        const bool ok = h.loadState(blob);
        loadedText = gsdf::chainText(d.model(), d.blockTypes());
        loadedPath = d.path();
        return ok;
      });
      const Out opened = render(rate, block, 2, s.l, s.r, &s.key, opening(fresh));
      const std::string t = tag(rate, block);
      check(restored.ok && opened.ok, t + ": the renders ran");
      check(loadedText == text && loadedPath == path, t + ": the session did not bring back the chain and its file");
      check(sameBits(restored, opened), t + ": the reopened session does not sound like the chain opened fresh");
      ++cases;
    }
  std::printf("%d cases: the session reopens bit for bit as the edited chain opened fresh\n", cases);
  return g_fail ? 1 : 0;
}

// ── session_format1 ────────────────────────────────────────────────────────────────────────────────────────────
// A session saved before SDK 2.5.0 holds its chain as format-1 text: test_chain.gsdf's, read through the conversion,
// plays as open expects (the input delayed 28 exactly), and the session written back holds format 2.
int sessionFormat1Mode(const gsdf::JsonValue& th) {
  std::vector<uint8_t> text;
  check(bench::readBytes(fixture("test_chain.gsdf"), text) && !text.empty(), "test_chain.gsdf reads");
  const std::string chain(text.begin(), text.end());
  int renders = 0;
  for (double rate : gsdftest::thresholdList(th, "rates_hz"))
    for (double blockD : gsdftest::thresholdList(th, "block_sizes"))
      for (double level : gsdftest::thresholdList(th, "levels_dbfs")) {
        const uint32_t block = (uint32_t) blockD;
        const Stim s = stimulus(th, rate, level, 0.25);
        bool loaded = false, rewritten = false;
        const Out o = render(rate, block, 2, s.l, s.r, &s.key, [&](ClapTestHost&, GsdfDsp& d) {
          gsdf::StateBag bag;
          bag.setInt(bench::kKeyFormat, 1);
          bag.setString(bench::kKeyChain, chain);
          bag.setString(bench::kKeyPath, fixture("test_chain.gsdf"));
          d.loadState(bag);
          loaded = d.isOpen() && d.refusal().empty() && isTestChainGraph(d);
          gsdf::StateBag out;
          d.saveState(out);
          rewritten = out.getInt(bench::kKeyFormat) == 1 &&
                      out.getString(bench::kKeyChain).find("\"format\": 2") != std::string::npos;
          return loaded;
        });
        const std::string t = tag(rate, block, std::to_string((int) level) + " dBFS");
        check(o.ok && loaded && rewritten, t + ": the format-1 session loaded as its graph and is saved as format 2");
        if (!o.ok) continue;
        expectDelayed(o, s, t);
        ++renders;
      }
  std::printf("%d renders of a format-1 session, each the input delayed 28 samples exactly, latency 28\n", renders);
  return g_fail ? 1 : 0;
}

// ── saveas ─────────────────────────────────────────────────────────────────────────────────────────────────────
std::vector<uint8_t> bytesOf(const std::string& path) {
  std::vector<uint8_t> b;
  bench::readBytes(path, b);
  return b;
}

// The file at `path` read back is the model: every block, bypass and wire, every setting bit for bit.
bool readsBackAs(const std::string& path, const GsdfDsp& d) {
  const gsdf::ChainRead r = gsdf::readChainFile(path, d.blockTypes());
  if (!r.ok || r.file.format != d.model().format || r.file.blocks.size() != d.model().blocks.size()) return false;
  for (size_t i = 0; i < r.file.blocks.size(); ++i) {
    const gsdf::ChainBlock &a = r.file.blocks[i], &b = d.model().blocks[i];
    if (a.id != b.id || a.block != b.block || a.bypass != b.bypass || a.settings.size() != b.settings.size() ||
        std::memcmp(a.settings.data(), b.settings.data(), a.settings.size() * sizeof(float)) != 0)
      return false;
  }
  return gsdf::chainText(r.file, d.blockTypes()) == gsdf::chainText(d.model(), d.blockTypes());
}

std::string textOf(const std::vector<uint8_t>& b) { return std::string(b.begin(), b.end()); }

// `t` with its top-level "map" member taken out, with the comma that joined it: what the Bench wrote, undone.
std::string withoutMap(const std::string& t) {
  const std::vector<bench::jsontext::Member> ms = bench::jsontext::members(t, bench::jsontext::skip(t, 0));
  for (size_t i = 0; i < ms.size(); ++i) {
    if (ms[i].key != "map") continue;
    if (i > 0) return t.substr(0, ms[i - 1].valueEnd) + t.substr(ms[i].valueEnd);
    const size_t next = bench::jsontext::skip(t, ms[i].valueEnd);
    const size_t to = next < t.size() && t[next] == ',' ? bench::jsontext::skip(t, next + 1) : ms[i].valueEnd;
    return t.substr(0, ms[i].keyBegin) + t.substr(to);
  }
  return t;
}

int saveasMode(const gsdf::JsonValue& th) {
  const fs::path dir = gsdf::testing::makeScratchDir("gsdf_bench_saveas_");
  const std::string v2 = (dir / "v2.gsdf").string(), v2Extras = (dir / "v2.extras.json").string();
  const std::vector<uint8_t> notes = bytesOf(fixture("with_notes.extras.json"));
  check(!notes.empty(), "the fixture's companion reads");
  std::vector<uint8_t> session;
  {
    ClapTestHost h;
    check(h.open(), "the host opens");
    GsdfDsp& d = dspOf(h);
    std::string why;
    check(d.openFile(fixture("with_notes.gsdf")).empty(), "with_notes.gsdf opens");
    check(d.setSetting("gain", 0, -7.25f), "a setting moves");
    check(d.saveAs(v2, &why), "save as v2.gsdf: " + why);
    check(d.path() == v2, "v2.gsdf is the open file after save as");
    check(readsBackAs(v2, d), "v2.gsdf does not read back as the chain, bit for bit");
    // The companion is carried with the map written into it (plan 03-04): with the map taken out, it is the old one
    // byte for byte.
    const std::vector<uint8_t> carried = bytesOf(v2Extras);
    check(withoutMap(textOf(carried)) == textOf(notes),
          "v2.extras.json less its map is not with_notes.extras.json byte for byte");
    check(std::string(carried.begin(), carried.end()).find("\"private_gui\"") != std::string::npos,
          "the private section was not kept");
    check(d.setSetting("tanh_saturator", 0, 6.5f) && d.save(&why), "save into v2.gsdf: " + why);
    check(readsBackAs(v2, d), "save did not write the chain back into v2.gsdf");
    check(withoutMap(textOf(bytesOf(v2Extras))) == textOf(notes), "save touched the companion beyond its map");
    // Into a folder that is not there: refused with a reason, nothing written, v2 still open.
    const fs::path missing = dir / "missing";
    why.clear();
    check(!d.saveAs((missing / "v3.gsdf").string(), &why) && !why.empty(), "save as into a missing folder");
    check(!fs::exists(missing), "save as into a missing folder made it");
    check(d.path() == v2, "a refused save as changed the open file");
    std::printf("refused save as: %s\n", why.c_str());
    check(h.saveState(session), "the session saves");
    h.close();
  }
  // Re-opened, v2.gsdf sounds as the chain did when it was saved (the session's copy of it), bit for bit.
  int cases = 0;
  const double level = gsdftest::thresholdList(th, "levels_dbfs")[1];
  for (double rate : gsdftest::thresholdList(th, "rates_hz"))
    for (double blockD : gsdftest::thresholdList(th, "block_sizes")) {
      const uint32_t block = (uint32_t) blockD;
      const Stim s = stimulus(th, rate, level, 0.5);
      const Out reopened = render(rate, block, 2, s.l, s.r, &s.key, opening(v2));
      const Out saved = render(rate, block, 2, s.l, s.r, &s.key,
                               [&](ClapTestHost& h, GsdfDsp&) { return h.loadState(session); });
      check(reopened.ok && saved.ok && sameBits(reopened, saved), tag(rate, block) + ": v2.gsdf reopened sounds different");
      ++cases;
    }
  std::printf("save as and save: chain bit for bit, companion byte for byte (%zu bytes), %d reopen renders\n",
              notes.size(), cases);
  return g_fail ? 1 : 0;
}

// ── format1_save ───────────────────────────────────────────────────────────────────────────────────────────────
// Every format-1 file (fixtures/format1: GSDF Test's, the instrument's and the apply test's old files, and nested.gsdf,
// every shape format 1 holds) opened and saved as: the file says "format": 2, and reopened renders bit for bit as the
// format-1 file did, with the key.
int format1SaveMode(const gsdf::JsonValue& th) {
  const fs::path dir = gsdf::testing::makeScratchDir("gsdf_bench_format1_");
  int cases = 0, files = 0;
  const double level = gsdftest::thresholdList(th, "levels_dbfs")[1];
  for (const char* name : {"test_current", "instrument_current", "apply_version", "nested"}) {
    const std::string old = (fs::path(g_fixtures) / "format1" / (std::string(name) + ".gsdf")).string();
    const std::string saved = (dir / (std::string(name) + ".gsdf")).string();
    {
      ClapTestHost h;
      std::string why;
      const bool ok = h.open() && dspOf(h).openFile(old).empty() && dspOf(h).saveAs(saved, &why);
      check(ok, std::string(name) + ": opened and saved as (" + why + ")");
      h.close();
    }
    std::vector<uint8_t> bytes;
    bench::readBytes(saved, bytes);
    const std::string text(bytes.begin(), bytes.end());
    check(text.find("\"format\": 2") != std::string::npos && text.find("\"chain\"") == std::string::npos,
          std::string(name) + ": the saved file is not format 2");
    ++files;
    for (double rate : gsdftest::thresholdList(th, "rates_hz"))
      for (double blockD : gsdftest::thresholdList(th, "block_sizes")) {
        const uint32_t block = (uint32_t) blockD;
        const Stim s = stimulus(th, rate, level, 0.5);
        const Out a = render(rate, block, 2, s.l, s.r, &s.key, opening(old));
        const Out b = render(rate, block, 2, s.l, s.r, &s.key, opening(saved));
        const std::string t = std::string(name) + ", " + tag(rate, block);
        check(a.ok && b.ok, t + ": the renders ran");
        check(sameBits(a, b) && a.latency == b.latency, t + ": saved as format 2 it sounds different");
        ++cases;
      }
  }
  std::printf("%d format-1 files saved as format 2, %d renders bit for bit the format-1 file's\n", files, cases);
  return g_fail ? 1 : 0;
}

// ── the map ────────────────────────────────────────────────────────────────────────────────────────────────────
gsdf::JsonValue jsonAt(const std::string& path) {
  const gsdf::CommentedJson doc = gsdf::parseCommentedJson(textOf(bytesOf(path)));
  if (!doc.ok) std::printf("%s does not parse: %s\n", path.c_str(), doc.error.c_str());
  return doc.root;
}

bool samePoint(bench::MapPoint a, bench::MapPoint b) { return a.x == b.x && a.y == b.y; }
std::string pointText(bench::MapPoint p) { return "(" + std::to_string(p.x) + ", " + std::to_string(p.y) + ")"; }

// Every node of `a` where `b` has it, and the views equal.
bool sameMap(const GsdfDsp& a, const GsdfDsp& b, const std::string& t) {
  bool ok = a.mapNodes() == b.mapNodes();
  for (const std::string& id : a.mapNodes())
    if (!samePoint(a.nodePosition(id), b.nodePosition(id))) {
      std::printf("  %s: %s at %s, was %s\n", t.c_str(), id.c_str(), pointText(b.nodePosition(id)).c_str(),
                  pointText(a.nodePosition(id)).c_str());
      ok = false;
    }
  const bench::MapView &va = a.mapView(), &vb = b.mapView();
  if (va.saved != vb.saved || va.zoom != vb.zoom || va.x != vb.x || va.y != vb.y) {
    std::printf("  %s: the view is %d %g (%g, %g), was %d %g (%g, %g)\n", t.c_str(), (int) vb.saved, vb.zoom, vb.x,
                vb.y, (int) va.saved, va.zoom, va.x, va.y);
    ok = false;
  }
  return ok;
}

int mapSaveMode() {
  const fs::path dir = gsdf::testing::makeScratchDir("gsdf_bench_map_save_");
  const std::string v2 = (dir / "v2.gsdf").string(), v2Extras = (dir / "v2.extras.json").string();
  const std::string oldText = textOf(bytesOf(fixture("with_notes.extras.json")));
  const gsdf::JsonValue old = jsonAt(fixture("with_notes.extras.json"));
  GsdfDsp d;
  check(d.openFile(fixture("with_notes.gsdf")).empty(), "with_notes.gsdf opens");
  check(d.setNodePosition("gain", 400.5f, 300.25f) && d.setNodePosition("in", 20.0f, 200.0f), "two nodes move");
  d.setMapView(1.5f, 10.0f, -20.0f);
  std::string why;
  check(d.saveAs(v2, &why), "save as v2.gsdf: " + why);
  const gsdf::JsonValue now = jsonAt(v2Extras);
  const gsdf::JsonValue& nodes = now["map"]["nodes"];
  check(now["map"]["format"].asInt() == 1, "the map section says format 1");
  check(nodes["gain"]["x"].asFloat() == 400.5f && nodes["gain"]["y"].asFloat() == 300.25f &&
            nodes["in"]["x"].asFloat() == 20.0f && nodes["in"]["y"].asFloat() == 200.0f,
        "the companion holds the moved positions");
  check(nodes.size() == d.mapNodes().size(), "the companion holds every node (" + std::to_string(nodes.size()) + ")");
  check(now["map"]["view"]["zoom"].asFloat() == 1.5f && now["map"]["view"]["x"].asFloat() == 10.0f &&
            now["map"]["view"]["y"].asFloat() == -20.0f,
        "the companion holds the view");
  for (const auto& m : old.members())
    check(now[m.first].toString() == m.second.toString(), "the companion's \"" + m.first + "\" is as it was, as JSON");
  check(now.size() == old.size() + 1, "the companion gained the map and nothing else");
  check(withoutMap(textOf(bytesOf(v2Extras))) == oldText,
        "with the map taken out, the companion is with_notes.extras.json byte for byte (member order, comments)");
  const std::string chainText = textOf(bytesOf(v2));
  check(chainText.find("\"map\"") == std::string::npos && chainText.find("\"x\"") == std::string::npos &&
            chainText.find("\"nodes\"") == std::string::npos && chainText.find("\"view\"") == std::string::npos,
        "the .gsdf holds no position or view");
  GsdfDsp again;
  check(again.openFile(v2).empty(), "v2.gsdf reopens");
  check(sameMap(d, again, "reopened"), "reopened, every position and the view are what was saved");
  // A second save writes the map in place: one map section, the rest as before.
  check(d.setNodePosition("tanh_saturator", 600.0f, 40.0f) && d.save(&why), "save: " + why);
  check(withoutMap(textOf(bytesOf(v2Extras))) == oldText, "saved again, the companion less its map is unchanged");
  check(jsonAt(v2Extras)["map"]["nodes"]["tanh_saturator"]["x"].asFloat() == 600.0f, "saved again, the move is in it");
  std::printf("map saved beside the version: %zu nodes, the view, %zu other sections kept\n", nodes.size(),
              old.size());
  return g_fail ? 1 : 0;
}

// Two boxes overlap when their intersection has area.
bool overlap(bench::MapPoint a, bench::MapPoint as, bench::MapPoint b, bench::MapPoint bs) {
  return a.x < b.x + bs.x && b.x < a.x + as.x && a.y < b.y + bs.y && b.y < a.y + as.y;
}

int mapLayoutMode() {
  const std::string path = (fs::path(g_fixtures) / "format1" / "test_current.gsdf").string();
  check(!fs::exists(bench::extrasPathOf(path)), "format1/test_current.gsdf has no companion");
  GsdfDsp d;
  check(d.openFile(path).empty(), "format1/test_current.gsdf opens");
  int wires = 0;
  for (const gsdf::ChainWire& w : d.model().wires) {
    const std::string a = bench::nodeOfEnd(w.from), b = bench::nodeOfEnd(w.to);
    check(d.nodePosition(a).x < d.nodePosition(b).x,
          "x increases along " + w.from + " -> " + w.to + ": " + pointText(d.nodePosition(a)) + " then " +
              pointText(d.nodePosition(b)));
    ++wires;
  }
  const std::vector<std::string> ids = d.mapNodes();
  float right = 0.0f, bottom = 0.0f, left = 1e9f, top = 1e9f;
  for (size_t i = 0; i < ids.size(); ++i) {
    const bench::MapPoint p = d.nodePosition(ids[i]), ps = bench::nodeSize(d.model(), d.blockTypes(), ids[i]);
    left = std::min(left, p.x), top = std::min(top, p.y);
    right = std::max(right, p.x + ps.x), bottom = std::max(bottom, p.y + ps.y);
    for (size_t k = i + 1; k < ids.size(); ++k) {
      const bench::MapPoint q = d.nodePosition(ids[k]), qs = bench::nodeSize(d.model(), d.blockTypes(), ids[k]);
      check(!overlap(p, ps, q, qs), ids[i] + " and " + ids[k] + " overlap");
    }
  }
  // GSDF Test's current.gsdf is this graph (out read as out_2): laid out, it fits the map's design size with a kPad
  // margin all round (the window shows it whole at 100 %).
  const float w = right - left + 2.0f * bench::ui::kPad, h = bottom - top + 2.0f * bench::ui::kPad;
  check(w <= bench::ui::kMapW && h <= bench::ui::kMapH,
        "laid out it fits the map's design size: " + std::to_string(w) + " x " + std::to_string(h) + " in " +
            std::to_string(bench::ui::kMapW) + " x " + std::to_string(bench::ui::kMapH));
  std::printf("laid out: %zu nodes, %d wires each left to right, no overlap, %g x %g\n", ids.size(), wires, w, h);
  return g_fail ? 1 : 0;
}

int mapSessionMode() {
  std::vector<uint8_t> blob;
  GsdfDsp before;  // what the session held, for comparing
  {
    ClapTestHost h;
    check(h.open(), "the host opens");
    GsdfDsp& d = dspOf(h);
    check(d.openFile(fixture("with_notes.gsdf")).empty(), "with_notes.gsdf opens");
    check(d.setNodePosition("parallel", 333.0f, 77.5f) && d.setNodePosition("out", 900.0f, 12.0f), "two nodes move");
    d.setMapView(0.75f, -4.0f, 8.0f);
    check(h.saveState(blob), "the session saves");
    gsdf::StateBag bag;
    d.saveState(bag);
    before.loadState(bag);
    check(before.nodePosition("parallel").x == 333.0f, "the comparison holds the moved node");
    h.close();
  }
  {
    ClapTestHost h;
    check(h.open() && h.loadState(blob), "the session loads");
    check(sameMap(before, dspOf(h), "session"), "the session brings back every position and the view");
    check(dspOf(h).nodePosition("parallel").x == 333.0f && dspOf(h).nodePosition("out").x == 900.0f,
          "the moved nodes are where they were moved");
    h.close();
  }
  // A session saved before bench.map existed: its graph laid out, no view.
  {
    GsdfDsp source;
    check(source.openFile(fixture("with_notes.gsdf")).empty(), "with_notes.gsdf opens");
    gsdf::StateBag old;
    old.setInt(bench::kKeyFormat, 1);
    old.setString(bench::kKeyChain, gsdf::chainText(source.model(), source.blockTypes()));
    old.setString(bench::kKeyPath, fixture("with_notes.gsdf"));
    GsdfDsp d, laid;
    d.loadState(old);
    check(d.isOpen() && d.refusal().empty(), "the old session loads: " + d.refusal());
    laid.loadState(old);
    laid.layOut();
    check(sameMap(laid, d, "old session") && !d.mapView().saved, "an old session is laid out, with no view");
  }
  std::printf("map session: positions and view kept; an old session laid out\n");
  return g_fail ? 1 : 0;
}

int mapBadCompanionMode() {
  const fs::path dir = gsdf::testing::makeScratchDir("gsdf_bench_map_bad_");
  const std::string chain = (dir / "bad_companion.gsdf").string();
  const std::string extras = (dir / "bad_companion.extras.json").string();
  fs::copy_file(fixture("bad_companion.gsdf"), chain);
  fs::copy_file(fixture("bad_companion.extras.json"), extras);
  const std::vector<uint8_t> bad = bytesOf(extras);
  GsdfDsp d;
  check(d.openFile(chain).empty(), "bad_companion.gsdf opens (its companion does not matter to the sound)");
  check(d.setNodePosition("gain", 500.0f, 20.0f) && d.setSetting("gain", 0, -2.0f), "a node and a setting move");
  std::string why;
  check(!d.save(&why), "save reports the map was not saved");
  check(why.find("bad_companion.extras.json") != std::string::npos && why.find("map was not saved") != std::string::npos,
        "the refusal names the companion: " + why);
  check(bytesOf(extras) == bad, "the companion is byte for byte as it was");
  check(readsBackAs(chain, d), "the chain itself was saved");
  const std::string v2Extras = (dir / "v2.extras.json").string();
  why.clear();
  check(!d.saveAs((dir / "v2.gsdf").string(), &why) && why.find("bad_companion.extras.json") != std::string::npos,
        "save as reports it too: " + why);
  check(bytesOf(v2Extras) == bad, "save as carried it byte for byte");
  std::printf("refused: %s\n", why.c_str());
  return g_fail ? 1 : 0;
}

int mapRenamedMode() {
  const fs::path dir = gsdf::testing::makeScratchDir("gsdf_bench_map_renamed_");
  const std::string chain = (dir / "renamed.gsdf").string(), extras = (dir / "renamed.extras.json").string();
  fs::copy_file(fixture("renamed.gsdf"), chain);
  fs::copy_file(fixture("renamed.extras.json"), extras);
  const gsdf::JsonValue old = jsonAt(extras);
  GsdfDsp d;
  check(d.openFile(chain).empty(), "renamed.gsdf (format 1) opens");
  check(d.renamed().count("out") && d.renamed().at("out") == "out_2", "its block out is read as out_2");
  std::string why;
  check(d.save(&why), "save: " + why);
  const gsdf::JsonValue now = jsonAt(extras);
  const gsdf::JsonValue& notes = now["notes"]["blocks"];
  check(notes["out_2"].asString() == old["notes"]["blocks"]["out"].asString() && !notes.has("out"),
        "the note on out is under out_2: " + notes.toString());
  check(notes["drive"].asString() == old["notes"]["blocks"]["drive"].asString() &&
            now["notes"]["overall"].asString() == old["notes"]["overall"].asString(),
        "the other notes are as they were");
  const std::string text = textOf(bytesOf(extras));
  check(text.find("\"drive\"") < text.find("\"out_2\"") && text.rfind("// Notes on a format-1 chain", 0) == 0,
        "the note keeps its place, and the comment is kept");
  check(now["map"]["nodes"].has("out_2"), "the map has out_2");
  std::printf("renamed: %s\n", notes.toString().c_str());
  return g_fail ? 1 : 0;
}

}  // namespace

int main(int argc, char** argv) {
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  if (argc < 4) {
    std::fprintf(stderr, "usage: bench_test <mode> <thresholds.json> <fixtures dir>\n");
    return 2;
  }
  const std::string mode = argv[1];
  const gsdf::JsonValue th = gsdftest::loadThresholds(argv[2]);
  g_fixtures = argv[3];
  int rc = 2;
  if (mode == "passthrough") rc = passthroughMode(th);
  else if (mode == "open") rc = openMode(th);
  else if (mode == "setting") rc = settingMode(th);
  else if (mode == "click") rc = clickMode(th, false);
  else if (mode == "click_selftest") rc = clickMode(th, true);
  else if (mode == "refuse") rc = refuseMode(th);
  else if (mode == "wire_refuse") rc = wireRefuseMode(th);
  else if (mode == "bypass") rc = bypassMode(th);
  else if (mode == "session_format1") rc = sessionFormat1Mode(th);
  else if (mode == "format1_save") rc = format1SaveMode(th);
  else if (mode == "latency") rc = latencyMode(th);
  else if (mode == "session") rc = sessionMode(th);
  else if (mode == "saveas") rc = saveasMode(th);
  else if (mode == "map_save") rc = mapSaveMode();
  else if (mode == "map_layout") rc = mapLayoutMode();
  else if (mode == "map_session") rc = mapSessionMode();
  else if (mode == "map_bad_companion") rc = mapBadCompanionMode();
  else if (mode == "map_renamed") rc = mapRenamedMode();
  else std::fprintf(stderr, "unknown mode %s\n", mode.c_str());
  std::printf("%s %s (%d failures)\n", mode.c_str(), rc == 0 ? "PASSED" : "FAILED", g_fail);
  return rc;
}
