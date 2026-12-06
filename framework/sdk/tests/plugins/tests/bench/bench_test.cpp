// GSDF Bench through the real CLAP wrapper (plan 02-03): what it promises, one mode per ctest.
//
//   bench_test <mode> <thresholds.json> <fixtures dir>
//     passthrough    nothing open: output == input bit for bit, every rate, block, level, width, key routed or not
//     open           test_chain.gsdf opened before activate: the input delayed 28 samples exactly; latency 28
//     setting        a setting moved between two blocks: identical before, the next block's first sample differs
//     click          one edit while playing (move, add, remove): finite, no DC, every step inside the crossover's
//                    bound
//     click_selftest the hard cut passed as that edit: must print FAIL (rule 8)
//     refuse         a file naming an unknown block is refused by name; the sound stays bit for bit
//     latency        28 with test_chain, 0 after the parallel is removed and the host restarts
//     session        an edited chain saved with the session renders bit for bit as the same chain opened fresh
//     saveas         save as writes the chain bit for bit and carries the companion byte for byte; save writes
//                    back; a folder that is not there is refused and nothing is written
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
int openMode(const gsdf::JsonValue& th) {
  constexpr size_t kDelay = 28;  // OversampledTanhSaturator::latencySamples(), the parallel's wet latency
  int renders = 0;
  for (double rate : gsdftest::thresholdList(th, "rates_hz"))
    for (double blockD : gsdftest::thresholdList(th, "block_sizes"))
      for (double level : gsdftest::thresholdList(th, "levels_dbfs")) {
        const uint32_t block = (uint32_t) blockD;
        const Stim s = stimulus(th, rate, level, 0.25);
        const Out o = render(rate, block, 2, s.l, s.r, &s.key, opening(fixture("test_chain.gsdf")));
        const std::string t = tag(rate, block, std::to_string((int) level) + " dBFS");
        check(o.ok, t + ": the render ran");
        if (!o.ok) continue;
        Vec wl(s.l.size(), 0.0f), wr(s.r.size(), 0.0f);
        for (size_t i = kDelay; i < s.l.size(); ++i) wl[i] = s.l[i - kDelay], wr[i] = s.r[i - kDelay];
        // Equal sample for sample (==): dry + 0 x wet turns the right channel's -0.0 at its start into +0.0, the
        // one place the bits differ and the value does not.
        check(o.l == wl && o.r == wr, t + ": not the input delayed 28 samples exactly");
        check(o.latency == kDelay, t + ": latency " + std::to_string(o.latency));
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

// The one edit: the gain to the front, a gain added at the end, the parallel removed (latency 28 -> 0).
bool edit(GsdfDsp& d) {
  return d.moveBlock("gain", 0) && d.addBlock("gain", "", d.model().chain.size()) == "gain_2" &&
         d.removeBlock("parallel");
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
      const bool removed = dspOf(h).removeBlock("parallel");
      h.process(in, out, 2, block, nullptr, 0);  // the audio thread takes the new chain
      dspOf(h).collect();
      // The host's restart: the wrapper asked for one when the latency moved; the host deactivates and activates.
      h.stopProcessing();
      const bool again = h.activate(rate, 1, block) && h.startProcessing();
      const uint32_t after = h.latency();
      check(before == 28, t + ": latency " + std::to_string(before) + " with test_chain open, not 28");
      check(removed && again && after == 0, t + ": latency " + std::to_string(after) + " after the parallel went");
      h.stopProcessing();
      h.close();
      ++cases;
    }
  std::printf("%d cases: latency 28 with test_chain, 0 after removing the parallel and the restart\n", cases);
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
    const bool ok = h.open() && opening(fixture("moved.gsdf"))(h, *(d = &dspOf(h))) && d->moveBlock("ducker", 0) &&
                    d->setSetting("gain", 0, -9.5f) && h.saveState(blob);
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

// ── saveas ─────────────────────────────────────────────────────────────────────────────────────────────────────
std::vector<uint8_t> bytesOf(const std::string& path) {
  std::vector<uint8_t> b;
  bench::readBytes(path, b);
  return b;
}

// The file at `path` read back is the model, every setting bit for bit.
bool readsBackAs(const std::string& path, const GsdfDsp& d) {
  const gsdf::ChainRead r = gsdf::readChainFile(path, d.blockTypes());
  if (!r.ok) return false;
  struct Same {
    static bool run(const std::vector<gsdf::ChainBlock>& a, const std::vector<gsdf::ChainBlock>& b) {
      if (a.size() != b.size()) return false;
      for (size_t i = 0; i < a.size(); ++i) {
        if (a[i].id != b[i].id || a[i].block != b[i].block || a[i].settings.size() != b[i].settings.size()) return false;
        if (std::memcmp(a[i].settings.data(), b[i].settings.data(), a[i].settings.size() * sizeof(float)) != 0)
          return false;
        if (!run(a[i].wet, b[i].wet)) return false;
      }
      return true;
    }
  };
  return r.file.format == d.model().format && Same::run(r.file.chain, d.model().chain);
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
    const std::vector<uint8_t> carried = bytesOf(v2Extras);
    check(carried == notes, "v2.extras.json is not with_notes.extras.json byte for byte");
    check(std::string(carried.begin(), carried.end()).find("\"private_gui\"") != std::string::npos,
          "the private section was not kept");
    check(d.setSetting("tanh_saturator", 0, 6.5f) && d.save(&why), "save into v2.gsdf: " + why);
    check(readsBackAs(v2, d), "save did not write the chain back into v2.gsdf");
    check(bytesOf(v2Extras) == notes, "save touched the companion");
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
  else if (mode == "latency") rc = latencyMode(th);
  else if (mode == "session") rc = sessionMode(th);
  else if (mode == "saveas") rc = saveasMode(th);
  else std::fprintf(stderr, "unknown mode %s\n", mode.c_str());
  std::printf("%s %s (%d failures)\n", mode.c_str(), rc == 0 ? "PASSED" : "FAILED", g_fail);
  return rc;
}
