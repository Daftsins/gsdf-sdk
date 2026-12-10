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
//     undo_steps      each kind of edit (add, insert, insertBetween, splice, connect, disconnect, moveWireEnd, move,
//                     bypass, remove, a 20-move setting gesture, tidy) is one undo step; undo and redo put the chain
//                     text and the map back exactly, and while playing the sound after the crossover is bit for bit
//                     a fresh Bench opened on the same chain; a refused edit, a move to the same point and an undo
//                     inside an open step leave no step
//     undo_limit      70 edits: 64 undos succeed, the 65th does not, the map is as after edit 6
//     undo_reset      openFile and loadState (with a chain, and empty) start a fresh history; save, save as keep it
//     tidy            format1/test_current.gsdf with every node at (0, 0): tidy lays it out left to right with no
//                     overlap as one undoable step, and the saved companion holds the positions
//     copy_paste      two wired blocks of test_chain.gsdf (one bypassed, one setting and both places moved) copied and
//                     pasted into another Bench and into the first: fresh ids, equal settings and bypass, exactly the
//                     wire between them (renamed), the places relative to each other as copied with the top-left at
//                     the pointer, one undo step; in and out alone copy to nothing; a whole .gsdf's text pastes its
//                     blocks and their inner wires only
//     paste_refuse    "hello", a text naming an unknown block, a file with no blocks and empty text each change
//                     nothing (chain, map, history) and say "can't paste: " with the reader's words
//     duplicate       test_current.gsdf's mix and its gain: the copies are fed from the same places and wired the same
//                     among themselves, nothing leaves them, they sit below the originals with no overlap, the render
//                     is bit for bit as before, one undo step
//     cut             a bypassed, retuned gain cut: gone with its wires, its text pastes back an equal block, undo
//                     (twice) brings everything back exactly
//     note_save       with_notes.gsdf, two sticky notes added (one of several lines with a quote, a backslash and a
//                     non-ASCII character), one moved, one resized, saved as: the companion's map.notes holds both
//                     (text, place, size), its other sections as they were (as JSON and byte for byte less the map),
//                     the .gsdf no note text; reopened and saved as again, the same notes
//     note_session    notes survive saveState/loadState; a session whose bench.map has no notes opens with none
//     note_undo       add, text, move, resize and remove note are one undo step each, and undo and redo give the
//                     exact notes before and after
//     extras_audio    a scratch extra on the audio thread (before and after the graph): its tap on test_chain's saturator
//                     is, bit for bit, what a second Bench with the saturator wired straight to out plays; its
//                     replacement of the output is what the host gets; a setting it writes by block id is the
//                     editor's write bit for bit, the saved model not moving; the sidechain is silence with channels
//                     when nothing is routed; BenchAudio's rate, block sizes and latency (28) are the host's; the
//                     block peak is the largest sample of the block's output
//     extras_sections with_notes.gsdf plus a companion holding "map", a claimed "scratch" and an unclaimed "other": the
//                     scratch extra gets "scratch"'s exact text on open, changes it and marks the file changed; after
//                     Save and Save As "map" is the plain Bench's map text, "scratch" the new text, "other" byte for
//                     byte; reopened, the extra receives the new text
//     extras_gsdf     test_chain.gsdf with two of the extras' boxes on the map (one fed from a wire, one moved), saved through
//                     Save As: its .gsdf is, byte for byte, what a Bench with no boxes saves of the same graph (and what
//                     gsdf::writeChainFile writes of the model), and no box id is in the .gsdf or the "map" section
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
  const float w = right - left + 2.0f * bench::ui::geo().pad, h = bottom - top + 2.0f * bench::ui::geo().pad;
  check(w <= bench::ui::geo().mapW && h <= bench::ui::geo().mapH,
        "laid out it fits the map's design size: " + std::to_string(w) + " x " + std::to_string(h) + " in " +
            std::to_string(bench::ui::geo().mapW) + " x " + std::to_string(bench::ui::geo().mapH));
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

// ── sticky notes (plan 04-03) ───────────────────────────────────────────────────────────────────────────────

// The notes as one text, every field, so two lists compare in one check.
std::string notesText(const GsdfDsp& d) {
  std::string s;
  for (const bench::Note& n : d.notes())
    s += n.id + "|" + std::to_string(n.x) + "|" + std::to_string(n.y) + "|" + std::to_string(n.w) + "|" +
         std::to_string(n.h) + "|" + n.text + "\n";
  return s;
}

// The words the checks write: two lines, a quote, a backslash and a character past ASCII (an en dash).
const char* const kHardText = "lower the drive\nkeep the \"air\" \\ \xE2\x80\x93 here";

int noteSaveMode() {
  const fs::path dir = gsdf::testing::makeScratchDir("gsdf_bench_note_save_");
  const std::string v2 = (dir / "v2.gsdf").string(), v2Extras = (dir / "v2.extras.json").string();
  const std::string v3 = (dir / "v3.gsdf").string(), v3Extras = (dir / "v3.extras.json").string();
  const std::string oldText = textOf(bytesOf(fixture("with_notes.extras.json")));
  const gsdf::JsonValue old = jsonAt(fixture("with_notes.extras.json"));
  GsdfDsp d;
  check(d.openFile(fixture("with_notes.gsdf")).empty(), "with_notes.gsdf opens");
  const std::string a = d.addNote({40.0f, 30.0f}), b = d.addNote({300.0f, 200.0f});
  check(a == "note" && b == "note_2", "the ids are note and note_2 (" + a + ", " + b + ")");
  check(d.setNoteText(a, kHardText) && d.setNoteText(b, "second"), "the words are set");
  check(d.setNoteBounds(a, 50.0f, 60.0f, d.notes()[0].w, d.notes()[0].h), "a note moves");
  check(d.setNoteBounds(b, 300.0f, 200.0f, 210.5f, 90.0f), "a note resizes");
  std::string why;
  check(d.saveAs(v2, &why), "save as v2.gsdf: " + why);
  const gsdf::JsonValue now = jsonAt(v2Extras);
  const gsdf::JsonValue& list = now["map"]["notes"];
  check(list.isArray() && list.size() == 2, "the companion's map.notes holds two notes");
  check(list.at(0)["id"].asString() == "note" && list.at(0)["text"].asString() == kHardText &&
            list.at(0)["x"].asFloat() == 50.0f && list.at(0)["y"].asFloat() == 60.0f &&
            list.at(0)["w"].asFloat() == d.notes()[0].w && list.at(0)["h"].asFloat() == d.notes()[0].h,
        "the first note's text, place and size are in the companion");
  check(list.at(1)["id"].asString() == "note_2" && list.at(1)["text"].asString() == "second" &&
            list.at(1)["x"].asFloat() == 300.0f && list.at(1)["y"].asFloat() == 200.0f &&
            list.at(1)["w"].asFloat() == 210.5f && list.at(1)["h"].asFloat() == 90.0f,
        "the second note's text, place and size are in the companion");
  check(now["notes"].toString() == old["notes"].toString() && now["private_gui"].toString() == old["private_gui"].toString(),
        "notes and private_gui are equal as JSON");
  check(withoutMap(textOf(bytesOf(v2Extras))) == oldText, "with the map taken out, the companion is as it was, byte for byte");
  const std::string chainText = textOf(bytesOf(v2));
  check(chainText.find("keep the") == std::string::npos && chainText.find("second") == std::string::npos &&
            chainText.find("note") == std::string::npos,
        "the .gsdf holds no note");
  GsdfDsp again;
  check(again.openFile(v2).empty(), "v2.gsdf reopens");
  check(!again.notes().empty() && notesText(again) == notesText(d), "reopened, the same notes:\n" + notesText(again));
  check(again.saveAs(v3, &why), "save as v3.gsdf: " + why);
  check(jsonAt(v3Extras)["map"]["notes"].toString() == list.toString(), "a further save as carries the notes");
  check(withoutMap(textOf(bytesOf(v3Extras))) == oldText, "the third companion less its map is as it was");
  std::printf("notes saved beside the version: %zu, text with quote, backslash, line break and en dash kept\n",
              d.notes().size());
  return g_fail ? 1 : 0;
}

int noteSessionMode() {
  std::vector<uint8_t> blob;
  std::string want;
  {
    ClapTestHost h;
    check(h.open(), "the host opens");
    GsdfDsp& d = dspOf(h);
    check(d.openFile(fixture("with_notes.gsdf")).empty(), "with_notes.gsdf opens");
    const std::string a = d.addNote({12.0f, 34.0f});
    check(d.setNoteText(a, kHardText) && d.setNoteBounds(a, 12.0f, 34.0f, 200.0f, 80.0f), "a note is written and sized");
    d.addNote({400.0f, 90.0f});
    want = notesText(d);
    check(h.saveState(blob), "the session saves");
    h.close();
  }
  {
    ClapTestHost h;
    check(h.open() && h.loadState(blob), "the session loads");
    check(!want.empty() && notesText(dspOf(h)) == want, "the session brings back the notes:\n" + notesText(dspOf(h)));
    h.close();
  }
  // A 2.5.0 session: bench.map with positions and no "notes".
  {
    GsdfDsp source;
    check(source.openFile(fixture("with_notes.gsdf")).empty(), "with_notes.gsdf opens");
    gsdf::StateBag older;
    source.saveState(older);
    check(older.getString(bench::kKeyMap).find("\"notes\"") == std::string::npos, "an older map has no notes member");
    GsdfDsp d;
    d.addNote({1.0f, 1.0f});  // nothing open yet: refused
    check(d.notes().empty(), "a note is not added with nothing open");
    d.loadState(older);
    check(d.isOpen() && d.notes().empty(), "a session with no notes opens with none");
  }
  // A session with notes loads over one that has others: only the session's remain.
  {
    GsdfDsp a, b;
    check(a.openFile(fixture("with_notes.gsdf")).empty() && b.openFile(fixture("with_notes.gsdf")).empty(), "both open");
    a.addNote({5.0f, 5.0f});
    gsdf::StateBag bag;
    b.saveState(bag);
    a.loadState(bag);
    check(a.notes().empty(), "loading a session without notes drops the ones there");
  }
  std::printf("note session: notes kept with the session; an older session has none\n");
  return g_fail ? 1 : 0;
}

int noteUndoMode() {
  GsdfDsp d;
  check(d.openFile(fixture("with_notes.gsdf")).empty(), "with_notes.gsdf opens");
  struct Edit {
    const char* label;
    std::function<void()> run;
  };
  std::string id;
  const std::vector<Edit> edits = {
      {"add note", [&] { id = d.addNote({100.0f, 100.0f}); }},
      {"note text", [&] { d.setNoteText(id, kHardText); }},
      {"move note", [&] { d.setNoteBounds(id, 150.0f, 120.0f, d.notes()[0].w, d.notes()[0].h); }},
      {"resize note", [&] { d.setNoteBounds(id, 150.0f, 120.0f, 220.0f, 70.0f); }},
      {"remove note", [&] { d.removeNote(id); }},
  };
  std::vector<std::string> states = {notesText(d)};
  for (const Edit& e : edits) {
    const size_t steps = d.undoSteps();
    e.run();
    check(d.undoSteps() == steps + 1, std::string(e.label) + " is one undo step (" + std::to_string(d.undoSteps() - steps) + ")");
    check(d.undoLabel() == e.label, std::string("the step is named \"") + e.label + "\", it is \"" + d.undoLabel() + "\"");
    states.push_back(notesText(d));
    check(states.back() != states[states.size() - 2], std::string(e.label) + " changed nothing");
  }
  for (size_t k = edits.size(); k > 0; --k) {
    check(d.undo(), std::string("undo ") + edits[k - 1].label);
    check(notesText(d) == states[k - 1], std::string("undo ") + edits[k - 1].label + " gives the notes before:\n" + notesText(d));
  }
  for (size_t k = 0; k < edits.size(); ++k) {
    check(d.redo(), std::string("redo ") + edits[k].label);
    check(notesText(d) == states[k + 1], std::string("redo ") + edits[k].label + " gives the notes after:\n" + notesText(d));
  }
  // The same edit twice (a move to where it is, text as it is, a note that is not there) leaves no step.
  const size_t steps = d.undoSteps();
  const std::string again = d.addNote({1.0f, 1.0f});
  d.setNoteText(again, "x");
  const size_t two = d.undoSteps();
  d.setNoteText(again, "x");
  d.setNoteBounds(again, d.notes()[0].x, d.notes()[0].y, d.notes()[0].w, d.notes()[0].h);
  d.setNoteText("nothing", "x");
  d.removeNote("nothing");
  check(two == steps + 2 && d.undoSteps() == two, "an edit that changes nothing leaves no step");
  std::printf("notes: add, text, move, resize, remove are one step each, undone and redone exactly\n");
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

// ── undo_steps, undo_limit, undo_reset, tidy (plan 04-01) ──────────────────────────────────────────────────────

// What an undo step holds, as the Bench takes it: the chain's text, a NUL byte, the map without its view.
std::string snap(const GsdfDsp& d) {
  std::string s = gsdf::chainText(d.model(), d.blockTypes());
  s.push_back('\0');
  return s + d.mapText(false);
}

void writeText(const std::string& path, const std::string& text) {
  std::FILE* f = std::fopen(path.c_str(), "wb");
  if (f) std::fwrite(text.data(), 1, text.size(), f), std::fclose(f);
}

// One kind of edit each, applied in this order to moved.gsdf (every block audible; ids: tanh_saturator, parallel, gain,
// ducker), each on the graph the ones before left. `audible`: the edit changes what is heard with the input alone (no
// key routed, so the ducker's envelope holds no state to differ; a wire from the saturator into the key is heard), which the render check judges both ways. The blocks
// added are saturators: a gain at its default is unity and would add nothing to hear.
struct Edit {
  const char* name;
  bool audible;
  std::function<bool(GsdfDsp&)> run;
};
std::vector<Edit> undoEdits() {
  return {
      {"addBlock", false, [](GsdfDsp& d) { return d.addBlock("tanh_saturator") == "tanh_saturator_2"; }},
      {"insertAfter", true,
       [](GsdfDsp& d) { return d.insertAfter("tanh_saturator", "parallel") == "tanh_saturator_3"; }},
      {"insertBetween", true,
       [](GsdfDsp& d) { return d.insertBetween("tanh_saturator", "gain", "ducker") == "tanh_saturator_4"; }},
      {"spliceBetween", true,
       [](GsdfDsp& d) { return d.spliceBetween("tanh_saturator_2", "tanh_saturator_3", "gain"); }},
      {"connect", true, [](GsdfDsp& d) { return d.connect("tanh_saturator", "ducker.key").empty(); }},
      {"disconnect", true, [](GsdfDsp& d) { return d.disconnect("tanh_saturator", "ducker.key"); }},
      {"moveWireEnd", true,
       [](GsdfDsp& d) { return d.moveWireEnd("gain", "tanh_saturator_4", "out").empty(); }},
      {"setNodePosition", false, [](GsdfDsp& d) { return d.setNodePosition("ducker", 500.0f, 300.0f); }},
      {"setBypass", true, [](GsdfDsp& d) { return d.setBypass("tanh_saturator", true); }},
      {"setting gesture (20 moves)", true,
       [](GsdfDsp& d) {
         d.beginStep("setting");
         bool ok = true;
         for (int i = 1; i <= 20; ++i) ok = d.setSetting("gain", 0, -0.5f * (float) i) && ok;
         d.endStep();
         return ok;
       }},
      {"removeBlock", true, [](GsdfDsp& d) { return d.removeBlock("tanh_saturator_2"); }},
      {"tidy", false, [](GsdfDsp& d) { d.tidy(); return true; }},
  };
}

int undoStepsMode(const gsdf::JsonValue& th) {
  const fs::path dir = gsdf::testing::makeScratchDir("gsdf_bench_undo_");
  const std::vector<Edit> edits = undoEdits();
  const double rate = gsdftest::thresholdList(th, "rates_hz")[1];
  const uint32_t block = (uint32_t) gsdftest::thresholdList(th, "block_sizes")[1];
  const Stim s = stimulus(th, rate, gsdftest::thresholdList(th, "levels_dbfs")[1], 0.9);
  const size_t at = changePoint(rate, block);
  // The crossover is 10 ms (thresholds ramp_ms) and a block's FIR history flushes in well under 0.2 s after it.
  const size_t from = std::min(s.l.size(), at + (size_t) std::llround(0.2 * rate));

  // Pass 1, on the model: each edit one step; undo and redo bring the snapshots back exactly.
  std::vector<std::string> beforeFile, afterFile;
  {
    GsdfDsp d;
    check(d.openFile(fixture("moved.gsdf")).empty() && !d.canUndo(), "moved.gsdf opens with no history");
    for (size_t i = 0; i < edits.size(); ++i) {
      const std::string n = edits[i].name;
      const std::string s0 = snap(d);
      const size_t steps = d.undoSteps();
      check(edits[i].run(d), n + ": the edit was taken");
      const std::string s1 = snap(d);
      check(d.undoSteps() == steps + 1, n + ": " + std::to_string(d.undoSteps() - steps) + " steps, wanted 1");
      check(s1 != s0, n + ": the edit changed nothing");
      beforeFile.push_back((dir / ("before_" + std::to_string(i) + ".gsdf")).string());
      afterFile.push_back((dir / ("after_" + std::to_string(i) + ".gsdf")).string());
      writeText(beforeFile.back(), s0.substr(0, s0.find('\0')));
      writeText(afterFile.back(), s1.substr(0, s1.find('\0')));
      check(d.undo(), n + ": undo returned false");
      check(snap(d) == s0, n + ": undo did not put the snapshot back exactly");
      check(d.undoSteps() == steps && d.canRedo(), n + ": the step count or redo after undo");
      check(d.redo(), n + ": redo returned false");
      check(snap(d) == s1, n + ": redo did not put the snapshot back exactly");
      check(d.undoSteps() == steps + 1 && !d.canRedo(), n + ": the step count or redo after redo");
    }
    check(d.undoLabel() == "tidy", "the label of the last step is \"tidy\": " + d.undoLabel());
    // A refused edit and a move to where the box is leave no step; undo inside an open step does nothing.
    const size_t steps = d.undoSteps();
    const std::string was = snap(d);
    check(!d.connect("gain", "in").empty(), "a wire into in is refused");
    const bench::MapPoint p = d.nodePosition("gain");
    check(d.setNodePosition("gain", p.x, p.y), "a move to the same point is taken");
    check(d.undoSteps() == steps && snap(d) == was, "a refused connect or a move to the same point left a step");
    d.beginStep("move");
    check(d.setNodePosition("gain", p.x + 40.0f, p.y), "a move inside an open step");
    const std::string mid = snap(d);
    check(!d.undo() && snap(d) == mid, "undo inside an open step returned true or changed something");
    check(!d.redo() && snap(d) == mid, "redo inside an open step returned true or changed something");
    d.endStep();
    check(d.undoSteps() == steps + 1, "the step that held the move");
  }

  // Pass 2, the sound: after each undo and each redo made while playing, once the crossover is over, the render is
  // bit for bit a fresh Bench that opened the same chain text.
  int renders = 0, audible = 0;
  for (size_t i = 0; i < edits.size(); ++i) {
    const auto replay = [&](GsdfDsp& d, bool andUndo) {
      bool ok = d.openFile(fixture("moved.gsdf")).empty();
      for (size_t k = 0; k <= i && ok; ++k) ok = edits[k].run(d);
      return ok && (!andUndo || d.undo());
    };
    const std::string t = std::string(edits[i].name) + " at " + tag(rate, block);
    const Out wantBefore = render(rate, block, 2, s.l, s.r, nullptr, opening(beforeFile[i]));
    const Out wantAfter = render(rate, block, 2, s.l, s.r, nullptr, opening(afterFile[i]));
    bool did = false;
    const Out undone = render(
        rate, block, 2, s.l, s.r, nullptr,
        [&](ClapTestHost&, GsdfDsp& d) { return replay(d, false); },
        [&](GsdfDsp& d, size_t pos) {
          if (pos == at) did = d.undo();
          return true;
        });
    check(wantBefore.ok && wantAfter.ok && undone.ok && did, t + ": the undo render ran");
    bool redid = false;
    const Out redone = render(
        rate, block, 2, s.l, s.r, nullptr,
        [&](ClapTestHost&, GsdfDsp& d) { return replay(d, true); },
        [&](GsdfDsp& d, size_t pos) {
          if (pos == at) redid = d.redo();
          return true;
        });
    check(redone.ok && redid, t + ": the redo render ran");
    const auto tailSame = [&](const Out& a, const Out& b) {
      return a.l.size() == b.l.size() && from < a.l.size() &&
             std::memcmp(a.l.data() + from, b.l.data() + from, (a.l.size() - from) * sizeof(float)) == 0 &&
             std::memcmp(a.r.data() + from, b.r.data() + from, (a.r.size() - from) * sizeof(float)) == 0;
    };
    // A pair of renders that sound the same would prove nothing: where the edit is audible the two chains must
    // sound apart, and the undone render must not be the one after it; where it is not, they must sound the same.
    check(tailSame(wantBefore, wantAfter) == !edits[i].audible,
          t + ": the chain before and after " + (edits[i].audible ? "sound the same, but the edit is audible"
                                                                    : "sound apart, but the edit is silent"));
    if (edits[i].audible) {
      ++audible;
      check(!tailSame(undone, wantAfter), t + ": the undo did not change the sound");
      check(!tailSame(redone, wantBefore), t + ": the redo did not change the sound");
    }
    check(tailSame(undone, wantBefore), t + ": after undo the sound is not the chain as it was, opened fresh");
    check(tailSame(redone, wantAfter), t + ": after redo the sound is not the chain as it was, opened fresh");
    renders += 2;
  }
  std::printf("%zu kinds of edit: each one step, undo and redo exact on the map and chain text, %d renders after the "
              "crossover bit for bit as a fresh Bench (%d of the edits audible)\n", edits.size(), renders, audible);
  return g_fail ? 1 : 0;
}

int undoLimitMode() {
  GsdfDsp d;
  check(d.openFile(fixture("test_chain.gsdf")).empty(), "test_chain.gsdf opens");
  // 70 edits, each to a point the one before was not at; UndoHistory keeps its default 64, the last 64 of them.
  for (int k = 1; k <= 70; ++k) check(d.setNodePosition("gain", 10.0f * (float) k, 100.0f), "edit " + std::to_string(k));
  check(d.undoSteps() == 64, "kept " + std::to_string(d.undoSteps()) + " steps, wanted 64");
  int undone = 0;
  while (d.undo()) ++undone;
  check(undone == 64, std::to_string(undone) + " undos succeeded, wanted 64");
  check(!d.undo(), "the 65th undo returned true");
  const bench::MapPoint p = d.nodePosition("gain");
  check(p.x == 60.0f && p.y == 100.0f, "after the undos gain sits at (" + std::to_string(p.x) + ", " +
                                            std::to_string(p.y) + "), wanted (60, 100): the state after edit 6");
  int redone = 0;
  while (d.redo()) ++redone;
  check(redone == 64 && d.nodePosition("gain").x == 700.0f, "redo brings back edit 70");
  std::printf("70 edits: 64 kept, 64 undone, the 65th refused, the map as after edit 6\n");
  return g_fail ? 1 : 0;
}

int undoResetMode() {
  const fs::path dir = gsdf::testing::makeScratchDir("gsdf_bench_undo_reset_");
  const std::string copy = (dir / "copy.gsdf").string();
  writeText(copy, textOf(bytesOf(fixture("test_chain.gsdf"))));
  GsdfDsp d;
  check(d.openFile(copy).empty(), "the copy opens");
  float next = 100.0f;  // each edit to a point the box was not at, so each is a step
  const auto edited = [&](const std::string& what) {
    next += 50.0f;
    const float a = next, b = next + 25.0f;
    check(d.setNodePosition("gain", a, 222.0f) && d.setNodePosition("gain", b, 222.0f) && d.undo() &&
              d.canUndo() && d.canRedo(),
          what + ": edits, one undone");
  };
  edited("before save");
  std::string why;
  check(d.save(&why), "save: " + why);
  check(d.canUndo() && d.canRedo(), "save kept the history");
  gsdf::StateBag withChain;
  d.saveState(withChain);
  gsdf::StateBag empty;
  GsdfDsp nothing;
  nothing.saveState(empty);
  check(d.saveAs((dir / "other.gsdf").string(), &why), "save as: " + why);
  check(d.canUndo() && d.canRedo(), "save as kept the history");
  d.openFile(fixture("moved.gsdf"));
  check(!d.canUndo() && !d.canRedo(), "openFile left a history");
  edited("before loadState with a chain");
  d.loadState(withChain);
  check(!d.canUndo() && !d.canRedo(), "loadState with a chain left a history");
  edited("before loadState with none");
  d.loadState(empty);
  check(!d.isOpen() && !d.canUndo() && !d.canRedo(), "loadState with no chain left a history");
  std::printf("openFile and loadState (with a chain, and empty) start a fresh history; save and save as keep it\n");
  return g_fail ? 1 : 0;
}

int tidyMode() {
  const fs::path dir = gsdf::testing::makeScratchDir("gsdf_bench_tidy_");
  const std::string copy = (dir / "test_current.gsdf").string();
  writeText(copy, textOf(bytesOf((fs::path(g_fixtures) / "format1" / "test_current.gsdf").string())));
  GsdfDsp d;
  check(d.openFile(copy).empty(), "test_current.gsdf opens");
  const std::vector<std::string> ids = d.mapNodes();
  for (const std::string& id : ids) check(d.setNodePosition(id, 0.0f, 0.0f), "node " + id + " moves to (0, 0)");
  const size_t steps = d.undoSteps();
  d.tidy();
  check(d.undoSteps() == steps + 1, "tidy made " + std::to_string(d.undoSteps() - steps) + " steps, wanted 1");
  check(d.undoLabel() == "tidy", "the step is named: " + d.undoLabel());
  for (const gsdf::ChainWire& w : d.model().wires) {
    const std::string a = bench::nodeOfEnd(w.from), b = bench::nodeOfEnd(w.to);
    check(d.nodePosition(a).x < d.nodePosition(b).x,
          "x increases along " + w.from + " -> " + w.to + ": " + pointText(d.nodePosition(a)) + " then " +
              pointText(d.nodePosition(b)));
  }
  float least = 1e9f, most = -1e9f;
  for (size_t i = 0; i < ids.size(); ++i) {
    const bench::MapPoint p = d.nodePosition(ids[i]), ps = bench::nodeSize(d.model(), d.blockTypes(), ids[i]);
    least = std::min(least, p.x), most = std::max(most, p.x);
    for (size_t k = i + 1; k < ids.size(); ++k) {
      const bench::MapPoint q = d.nodePosition(ids[k]), qs = bench::nodeSize(d.model(), d.blockTypes(), ids[k]);
      check(!overlap(p, ps, q, qs), ids[i] + " and " + ids[k] + " overlap");
    }
  }
  check(d.nodePosition("in").x == least && d.nodePosition("out").x == most, "in is not the leftmost or out the rightmost");
  std::string why;
  check(d.save(&why), "save: " + why);
  const gsdf::JsonValue nodes = jsonAt(bench::extrasPathOf(copy))["map"]["nodes"];
  bool saved = nodes.size() == ids.size();
  for (const std::string& id : ids)
    saved = saved && nodes[id]["x"].asFloat() == d.nodePosition(id).x && nodes[id]["y"].asFloat() == d.nodePosition(id).y;
  check(saved, "the companion's map.nodes is not the tidy positions");
  check(d.undo(), "undo after tidy");
  for (const std::string& id : ids)
    check(d.nodePosition(id).x == 0.0f && d.nodePosition(id).y == 0.0f, id + " is not back at (0, 0) after undo");
  std::printf("tidy: %zu nodes left to right, no overlap, one step, saved, undone to (0, 0)\n", ids.size());
  return g_fail ? 1 : 0;
}


// ── copy_paste, paste_refuse, duplicate, cut (plan 04-02) ───────────────────────────────────────────────────────

// How many wires of `d` start or end at a node of `ids` (a wire's ends are "<id>" or "<id>.<port>").
bool touches(const gsdf::ChainWire& w, const std::vector<std::string>& ids) {
  const auto has = [&](const std::string& n) { return std::find(ids.begin(), ids.end(), n) != ids.end(); };
  return has(bench::nodeOfEnd(w.from)) || has(bench::blockOfSink(w.to));
}
std::vector<gsdf::ChainWire> wiresTouching(const GsdfDsp& d, const std::vector<std::string>& ids) {
  std::vector<gsdf::ChainWire> v;
  for (const gsdf::ChainWire& w : d.model().wires)
    if (touches(w, ids)) v.push_back(w);
  return v;
}
bool hasWireIn(const GsdfDsp& d, const std::string& from, const std::string& to) {
  for (const gsdf::ChainWire& w : d.model().wires)
    if (w.from == from && w.to == to) return true;
  return false;
}
std::string wireList(const std::vector<gsdf::ChainWire>& v) {
  std::string s;
  for (const gsdf::ChainWire& w : v) s += (s.empty() ? "" : ", ") + w.from + ">" + w.to;
  return s;
}
bool sameBlock(const gsdf::ChainBlock& a, const gsdf::ChainBlock& b) {
  return a.block == b.block && a.bypass == b.bypass && a.settings.size() == b.settings.size() &&
         std::memcmp(a.settings.data(), b.settings.data(), a.settings.size() * sizeof(float)) == 0;
}
bool near(float a, float b) { return std::fabs(a - b) <= 1e-3f; }

int copyPasteMode() {
  GsdfDsp a;
  check(a.openFile(fixture("test_chain.gsdf")).empty(), "test_chain.gsdf opens in A");
  // Its blocks: tanh_saturator -> parallel.wet, and parallel -> gain -> ducker. The two that are wired together are
  // copied: the saturator retuned, the dry/wet bypassed, both boxes moved.
  check(a.setSetting("tanh_saturator", 0, 7.0f) && a.setBypass("parallel", true) &&
            a.setNodePosition("tanh_saturator", 300.0f, 200.0f) && a.setNodePosition("parallel", 700.0f, 260.0f),
        "A's two blocks are edited");
  const std::vector<std::string> pair = {"tanh_saturator", "parallel"};
  const std::string text = a.copyText(pair);
  check(text.rfind(bench::kClipTag, 0) == 0, "the text starts with the place comment");
  const gsdf::ChainRead copied = gsdf::readChain(text, a.blockTypes());
  check(copied.ok && copied.file.blocks.size() == 2 && copied.file.wires.size() == 1 &&
            copied.file.wires[0].from == "tanh_saturator" && copied.file.wires[0].to == "parallel.wet",
        "the text is still a .gsdf: the two blocks and the one wire between them: " + copied.error);
  check(a.copyText({"in", "out"}).empty() && a.copyText({"in"}).empty() && a.copyText({"nothing"}).empty() &&
            a.copyText({}).empty(),
        "in and out alone, unknown ids and nothing copy to empty text");
  check(a.copyText({"in", "gain", "out"}).find("\"gain\"") != std::string::npos &&
            a.copyText({"in", "gain", "out"}).find("\"in\"") == std::string::npos,
        "in and out are skipped from a group");

  // Into another Bench with another file open: its ids differ, so the pasted ones keep their names.
  GsdfDsp b;
  check(b.openFile((fs::path(g_fixtures) / "format1" / "test_current.gsdf").string()).empty(), "test_current.gsdf opens in B");
  const std::string before = snap(b);
  const size_t steps = b.undoSteps();
  const bench::MapPoint at{50.0f, 80.0f};
  std::string why;
  const std::vector<std::string> inB = b.paste(text, at, &why);
  check(inB.size() == 2 && why.empty(), "the paste into B was taken: " + why);
  if (inB.size() == 2) {
    check(inB[0] == "tanh_saturator" && inB[1] == "parallel", "B's new ids: " + inB[0] + ", " + inB[1]);
    for (size_t i = 0; i < 2; ++i) {
      const gsdf::ChainBlock* was = bench::findBlock(a.model(), pair[i]);
      const gsdf::ChainBlock* now = bench::findBlock(b.model(), inB[i]);
      check(was && now && sameBlock(*was, *now), pair[i] + ": type, settings and bypass are as copied");
    }
    check(bench::findBlock(b.model(), "parallel")->bypass && bench::findBlock(b.model(), "tanh_saturator")->settings[0] == 7.0f,
          "bypass and the moved setting arrived");
    const std::vector<gsdf::ChainWire> w = wiresTouching(b, inB);
    check(w.size() == 1 && w[0].from == "tanh_saturator" && w[0].to == "parallel.wet",
          "exactly the wire between them: " + wireList(w));
    const bench::MapPoint p = b.nodePosition("tanh_saturator"), q = b.nodePosition("parallel");
    check(near(p.x, at.x) && near(p.y, at.y) && near(q.x - p.x, 400.0f) && near(q.y - p.y, 60.0f),
          "the places are as copied, the top-left at the pointer: " + pointText(p) + " " + pointText(q));
    check(b.undoSteps() == steps + 1 && b.undoLabel() == "paste", "one step, named paste");
    check(b.undo() && snap(b) == before, "one undo removes both blocks, their wire and their boxes");
  }

  // Into A itself: ids made fresh.
  const std::string beforeA = snap(a);
  const size_t stepsA = a.undoSteps();
  const std::vector<std::string> inA = a.paste(text, {500.0f, 400.0f}, &why);
  check(inA.size() == 2 && inA[0] == "tanh_saturator_2" && inA[1] == "parallel_2",
        "A's pasted ids are the _2 ones: " + (inA.empty() ? why : inA[0]));
  if (inA.size() == 2) {
    check(sameBlock(*bench::findBlock(a.model(), inA[0]), *bench::findBlock(a.model(), "tanh_saturator")) &&
              sameBlock(*bench::findBlock(a.model(), inA[1]), *bench::findBlock(a.model(), "parallel")),
          "the copies equal the originals in type, settings and bypass");
    check(hasWireIn(a, "tanh_saturator_2", "parallel_2.wet") && wiresTouching(a, inA).size() == 1,
          "A holds exactly tanh_saturator_2 -> parallel_2.wet among the copies: " + wireList(wiresTouching(a, inA)));
    check(a.undoSteps() == stepsA + 1 && a.undo() && snap(a) == beforeA, "one undo removes them all");
  }

  // A whole .gsdf file's text (no comment; wires to in and out): its blocks and the wires among them only.
  for (const std::string& source : {textOf(bytesOf(fixture("moved.gsdf"))), gsdf::chainText(a.model(), a.blockTypes())}) {
    GsdfDsp c;
    check(c.openFile((fs::path(g_fixtures) / "format1" / "test_current.gsdf").string()).empty(), "test_current.gsdf opens in C");
    const gsdf::ChainRead file = gsdf::readChain(source, c.blockTypes());
    size_t inner = 0, outer = 0;
    for (const gsdf::ChainWire& w : file.file.wires)
      (bench::nodeOfEnd(w.from) == "in" || w.to == "out" ? outer : inner) += 1;
    const size_t wiresBefore = c.model().wires.size(), blocksBefore = c.model().blocks.size();
    const bench::MapPoint where{120.0f, 90.0f};
    const std::vector<std::string> made = c.paste(source, where, &why);
    check(file.ok && made.size() == file.file.blocks.size() && c.model().blocks.size() == blocksBefore + made.size(),
          "the file's " + std::to_string(file.file.blocks.size()) + " blocks arrive: " + why);
    check(outer > 0 && c.model().wires.size() == wiresBefore + inner,
          "only the " + std::to_string(inner) + " wires among them come (" + std::to_string(outer) + " to or from in and out stay behind): " +
              std::to_string(c.model().wires.size() - wiresBefore));
    for (size_t i = wiresBefore; i < c.model().wires.size(); ++i)
      check(c.model().wires[i].from != "in" && c.model().wires[i].from != "in.sidechain" && c.model().wires[i].to != "out",
            "no pasted wire touches in or out: " + c.model().wires[i].from + ">" + c.model().wires[i].to);
    float x = 1e9f, y = 1e9f;
    for (size_t i = 0; i < made.size(); ++i) {
      x = std::min(x, c.nodePosition(made[i]).x), y = std::min(y, c.nodePosition(made[i]).y);
      for (size_t k = i + 1; k < made.size(); ++k)
        check(!overlap(c.nodePosition(made[i]), bench::nodeSize(c.model(), c.blockTypes(), made[i]),
                       c.nodePosition(made[k]), bench::nodeSize(c.model(), c.blockTypes(), made[k])),
              made[i] + " and " + made[k] + " overlap");
    }
    check(near(x, where.x) && near(y, where.y), "with no comment they are laid out from the pointer: " + pointText({x, y}));
  }
  std::printf("copy and paste: fresh ids, settings, bypass, the wire and the places carried into another Bench and into the "
              "same one, one undo each\n");
  return g_fail ? 1 : 0;
}

int pasteRefuseMode() {
  GsdfDsp d;
  check(d.openFile((fs::path(g_fixtures) / "format1" / "test_current.gsdf").string()).empty(), "test_current.gsdf opens");
  check(d.setNodePosition("duck", 600.0f, 300.0f) && d.undo() == true && d.setNodePosition("duck", 610.0f, 300.0f),
        "a history to leave alone");
  struct Case {
    const char* name;
    std::string text;
    bool readerSays;  // the reader refuses it, so its words are in the reason
  };
  const std::vector<Case> cases = {
      {"hello", "hello", true},
      {"a text naming an unknown block", textOf(bytesOf(fixture("unknown_block.gsdf"))), true},
      {"a file with no blocks", "{\"format\": 2, \"blocks\": [], \"wires\": []}", false},
      {"empty text", "", false},
      {"only white space", " \n\t ", false},
  };
  for (const Case& c : cases) {
    const std::string chain = gsdf::chainText(d.model(), d.blockTypes()), map = d.mapText(false), name = c.name;
    const size_t steps = d.undoSteps();
    const bool redo = d.canRedo();
    std::string why = "left over";
    const std::vector<std::string> made = d.paste(c.text, {10.0f, 10.0f}, &why);
    check(made.empty(), name + ": no ids");
    check(gsdf::chainText(d.model(), d.blockTypes()) == chain && d.mapText(false) == map && d.undoSteps() == steps &&
              d.canRedo() == redo,
          name + ": the chain, the map or the history changed");
    check(why.rfind("can't paste: ", 0) == 0 && why.size() > std::strlen("can't paste: "), name + ": the reason: " + why);
    if (c.readerSays) {
      const gsdf::ChainRead r = gsdf::readChain(c.text, d.blockTypes());
      check(!r.ok && why == "can't paste: " + r.error, name + ": the reader's words are in it: " + why);
    }
    check(d.refusal() == why, name + ": the window's refusal line says it too: " + d.refusal());
    std::printf("%s -> %s\n", c.name, why.c_str());
  }
  return g_fail ? 1 : 0;
}

int duplicateMode(const gsdf::JsonValue& th) {
  const std::string path = (fs::path(g_fixtures) / "format1" / "test_current.gsdf").string();
  GsdfDsp d;
  check(d.openFile(path).empty(), "test_current.gsdf opens");
  // The format-1 reader names the block this fixture calls "out" out_2: it is GSDF Test's gain.
  check(bench::findBlock(d.model(), "mix") && bench::findBlock(d.model(), "out_2") &&
            bench::findBlock(d.model(), "out_2")->block == "gain",
        "mix and its gain (out_2) are there");
  const std::string before = snap(d);
  const size_t steps = d.undoSteps();
  const std::vector<gsdf::ChainWire> wiresBefore = d.model().wires;
  const std::vector<std::string> originals = {"mix", "out_2"};
  const std::vector<std::string> made = d.duplicate(originals);
  check(made.size() == 2 && made[0] == "mix_2" && made[1] == "out_3", "the copies' ids: " + (made.empty() ? "none" : made[0]));
  if (made.size() != 2) return 1;
  // Fed from the same places: mix_2's dry and wet from in and drive, as mix's are; wired among themselves.
  const std::vector<gsdf::ChainWire> mine = wiresTouching(d, made);
  check(mine.size() == 3 && hasWireIn(d, "in", "mix_2.dry") && hasWireIn(d, "drive", "mix_2.wet") &&
            hasWireIn(d, "mix_2", "out_3"),
        "the copies get in -> mix_2.dry, drive -> mix_2.wet and mix_2 -> out_3, nothing more: " + wireList(mine));
  bool leaves = false;
  for (const gsdf::ChainWire& w : d.model().wires) leaves = leaves || w.from == "out_3" || (w.from == "mix_2" && w.to != "out_3");
  check(!leaves, "nothing leaves the copies but the wire between them");
  check(d.model().wires.size() == wiresBefore.size() + 3 &&
            std::equal(wiresBefore.begin(), wiresBefore.end(), d.model().wires.begin(),
                       [](const gsdf::ChainWire& x, const gsdf::ChainWire& y) { return x.from == y.from && x.to == y.to; }),
        "the originals' wires are untouched, in order");
  for (size_t i = 0; i < 2; ++i)
    check(sameBlock(*bench::findBlock(d.model(), originals[i]), *bench::findBlock(d.model(), made[i])),
          made[i] + " equals " + originals[i] + " in type, settings and bypass");
  // Below the originals' bounding box, kPad under it, no overlap with anything.
  float bottom = -1e9f, topCopies = 1e9f;
  for (const std::string& id : originals)
    bottom = std::max(bottom, d.nodePosition(id).y + bench::nodeSize(d.model(), d.blockTypes(), id).y);
  for (const std::string& id : made) topCopies = std::min(topCopies, d.nodePosition(id).y);
  check(near(topCopies, bottom + bench::ui::geo().pad), "the copies start kPad under the originals: " + std::to_string(topCopies) +
                                                      " for " + std::to_string(bottom + bench::ui::geo().pad));
  for (size_t i = 0; i < 2; ++i)
    check(near(d.nodePosition(made[i]).x, d.nodePosition(originals[i]).x), made[i] + " is straight under " + originals[i]);
  const std::vector<std::string> nodes = d.mapNodes();
  for (const std::string& m : made)
    for (const std::string& n : nodes)
      if (m != n)
        check(!overlap(d.nodePosition(m), bench::nodeSize(d.model(), d.blockTypes(), m), d.nodePosition(n),
                       bench::nodeSize(d.model(), d.blockTypes(), n)),
              m + " and " + n + " overlap");
  check(d.undoSteps() == steps + 1 && d.undoLabel() == "duplicate", "one step, named duplicate");
  const std::string after = snap(d);
  check(d.undo() && snap(d) == before && d.undoSteps() == steps, "one undo removes the copies and their boxes");
  check(d.redo() && snap(d) == after, "redo brings them back exactly");
  check(d.duplicate({"in", "out"}).empty() && d.undoSteps() == steps + 1, "in and out are never copied");

  // The sound: the copies reach nothing, so once the crossover is over the render is the one before.
  const double rate = gsdftest::thresholdList(th, "rates_hz")[1];
  const uint32_t block = (uint32_t) gsdftest::thresholdList(th, "block_sizes")[1];
  const Stim s = stimulus(th, rate, gsdftest::thresholdList(th, "levels_dbfs")[1], 0.9);
  const size_t at = changePoint(rate, block);
  // The crossover is 10 ms (thresholds ramp_ms) and a block's FIR history flushes in well under 0.2 s after it.
  const size_t from = std::min(s.l.size(), at + (size_t) std::llround(0.2 * rate));
  const Out plain = render(rate, block, 2, s.l, s.r, nullptr, opening(path));
  bool did = false;
  const Out duplicated = render(rate, block, 2, s.l, s.r, nullptr, opening(path), [&](GsdfDsp& g, size_t pos) {
    if (pos == at) did = g.duplicate(originals).size() == 2;
    return true;
  });
  const auto tailSame = [&](const Out& x, const Out& y) {
    return x.l.size() == y.l.size() && from < x.l.size() &&
           std::memcmp(x.l.data() + from, y.l.data() + from, (x.l.size() - from) * sizeof(float)) == 0 &&
           std::memcmp(x.r.data() + from, y.r.data() + from, (x.r.size() - from) * sizeof(float)) == 0;
  };
  check(plain.ok && duplicated.ok && did, "the renders ran and the duplicate was made while playing");
  check(tailSame(plain, duplicated), "after the crossover the render is bit for bit the one before the duplicate");
  // A render that could not tell would prove nothing: wiring a copy out must be heard.
  bool wired = false;
  const Out heard = render(rate, block, 2, s.l, s.r, nullptr, opening(path), [&](GsdfDsp& g, size_t pos) {
    if (pos == at) {
      const std::vector<std::string> m = g.duplicate({"out_2"});
      wired = m.size() == 1 && g.connect(m[0], "out").empty();
    }
    return true;
  });
  check(heard.ok && wired && !tailSame(plain, heard), "wiring a copy to out is heard (the check can tell)");
  std::printf("duplicate: %zu wires on the copies, below the originals, silent, one step\n", mine.size());
  return g_fail ? 1 : 0;
}

int cutMode() {
  const std::string path = (fs::path(g_fixtures) / "format1" / "test_current.gsdf").string();
  GsdfDsp d;
  check(d.openFile(path).empty(), "test_current.gsdf opens");
  check(d.setSetting("out_2", 0, -3.5f) && d.setBypass("out_2", true), "its gain is retuned and bypassed");
  const gsdf::ChainBlock gain = *bench::findBlock(d.model(), "out_2");
  const bench::MapPoint place = d.nodePosition("out_2");
  const std::string before = snap(d);
  const size_t steps = d.undoSteps();
  std::string text = "left over";
  check(d.cut({"in", "out"}, &text).empty() && text.empty() && d.undoSteps() == steps && snap(d) == before,
        "cutting in and out alone does nothing and makes no step");
  const std::vector<std::string> gone = d.cut({"out_2"}, &text);
  check(gone.size() == 1 && gone[0] == "out_2", "out_2 is cut");
  const std::vector<std::string> nodesNow = d.mapNodes();  // one copy: the two iterators must be of the same vector
  check(!bench::findBlock(d.model(), "out_2") && wiresTouching(d, {"out_2"}).empty() &&
            std::find(nodesNow.begin(), nodesNow.end(), "out_2") == nodesNow.end(),
        "out_2, its wires and its box are gone");
  check(d.undoSteps() == steps + 1 && d.undoLabel() == "cut", "one step, named cut");
  check(text.rfind(bench::kClipTag, 0) == 0, "the text is Copy's");
  std::string why;
  const std::vector<std::string> back = d.paste(text, place, &why);
  check(back.size() == 1 && back[0] == "out_2" && sameBlock(gain, *bench::findBlock(d.model(), "out_2")),
        "the text pastes an equal block: " + why);
  check(near(d.nodePosition("out_2").x, place.x) && near(d.nodePosition("out_2").y, place.y),
        "at the place it was cut from");
  check(d.undo() && d.undo() && snap(d) == before, "undoing the paste and the cut brings back the block, its wires and its box exactly");
  check(d.redo() && !bench::findBlock(d.model(), "out_2"), "redo cuts it again");
  std::printf("cut: gone with its wires, pasted back equal, undone exactly\n");
  return g_fail ? 1 : 0;
}

// ── extras_sections: named sections of the companion through the extras hook ─────────────────────────────────────

// A scratch extra claiming "scratch" (and "map", which is the Bench's own and must be ignored, and "idle", which it
// never gives text for); it notes every list it is opened with.
struct SectionExtras : gsdf::BenchExtras {
  float preferredHeight() const override { return 0.0f; }
  void attach(gsdf::gfx::Widget&, const gsdf::BenchView&) override {}
  void update(const gsdf::BenchView&) override {}
  void detach() override {}
  void connect(gsdf::BenchHost& h) override { host = &h; }
  std::vector<std::string> sectionNames() const override { return {"scratch", "map", "idle"}; }
  void sectionsOpened(const std::vector<std::pair<std::string, std::string>>& sections) override {
    opened.push_back(sections);
  }
  std::string sectionText(const std::string& name) const override { return name == "scratch" ? text : std::string(); }
  gsdf::BenchHost* host = nullptr;
  std::string text;
  std::vector<std::vector<std::pair<std::string, std::string>>> opened;
};

// The text of top-level member `key` of the JSON object text `t` (empty: none).
std::string memberText(const std::string& t, const std::string& key) {
  const std::vector<bench::jsontext::Member> ms = bench::jsontext::members(t, bench::jsontext::skip(t, 0));
  const bench::jsontext::Member* m = bench::jsontext::find(ms, key);
  return m ? t.substr(m->valueBegin, m->valueEnd - m->valueBegin) : std::string();
}

// A scratch extra with two boxes of its own, generic names, noting what it is told.
struct BoxExtras : gsdf::BenchExtras {
  float preferredHeight() const override { return 0.0f; }
  void attach(gsdf::gfx::Widget&, const gsdf::BenchView&) override {}
  void update(const gsdf::BenchView&) override {}
  void detach() override {}
  void connect(gsdf::BenchHost& h) override { host = &h; }
  void boxMoved(const std::string& id, float x, float y) override { moved.push_back(id + " " + std::to_string((int) x)); (void) y; }
  void boxInputChanged(const std::string& id, const std::string& from) override { inputs.push_back(id + "<-" + from); }
  gsdf::BenchHost* host = nullptr;
  std::vector<std::string> moved, inputs;
};

int extrasGsdfMode() {
  const fs::path dir = gsdf::testing::makeScratchDir("gsdf_bench_extras_gsdf_");
  const std::string src = (dir / "chain.gsdf").string();
  fs::copy_file(fixture("test_chain.gsdf"), src);
  std::string why;

  // The plain Bench's own file, saved by a Bench with no extras' boxes.
  const std::string plain = (dir / "plain.gsdf").string(), plainExtras = (dir / "plain.extras.json").string();
  {
    GsdfDsp d;
    check(d.openFile(src).empty(), "test_chain.gsdf opens");
    check(d.saveAs(plain, &why), "the plain Bench saves: " + why);
  }
  const std::string plainText = textOf(bytesOf(plain));
  check(!plainText.empty(), "the plain Bench's .gsdf has text");

  static BoxExtras ex;
  check(gsdf::registerBenchExtras(ex), "the scratch extra registers");
  gsdf::gfx::EditorHost host;
  GsdfDsp d;
  std::unique_ptr<gsdf::gfx::AudioProcessorEditor> made = d.createEditor(host);
  check(d.openFile(src).empty(), "test_chain.gsdf opens with the extra");
  check(ex.host != nullptr, "the extra is connected to a window");
  gsdf::BenchBox a, b;
  a.id = "probe a";
  a.title = "probe a";
  a.x = 600.0f;
  a.y = 40.0f;
  a.inputFrom = "tanh_saturator";  // fed from a wire's end
  b.id = "probe b";
  b.title = "probe b";
  b.x = 600.0f;
  b.y = 200.0f;
  ex.host->setBoxes({a, b});
  check(d.boxes().size() == 2 && ex.host->boxTap("probe a") >= 0 && ex.host->boxTap("probe b") < 0,
        "two boxes; the fed one has a tap, the other none");
  check(d.setBoxPlace("probe b", 650.0f, 210.0f) && ex.moved == std::vector<std::string>{"probe b 650"},
        "a box moved is told to the extra");
  check(d.setBoxInput("probe b", "in") && ex.inputs == std::vector<std::string>{"probe b<-in"} && ex.host->boxTap("probe b") >= 0,
        "a box's input set is told to the extra and tapped");

  const std::string boxed = (dir / "boxed.gsdf").string(), boxedExtras = (dir / "boxed.extras.json").string();
  check(d.saveAs(boxed, &why), "Save As with boxes on the map: " + why);
  const std::string boxedText = textOf(bytesOf(boxed));
  check(boxedText == plainText, "the .gsdf with boxes is byte for byte the plain Bench's");
  gsdf::ChainRead r = gsdf::readChain(plainText, d.blockTypes());
  check(r.ok && gsdf::chainText(r.file, d.blockTypes()) == boxedText, "and what gsdf::chainText writes of the model");
  const std::string companion = textOf(bytesOf(boxedExtras));
  check(companion.find("probe") == std::string::npos, "no box id is in the companion, so none in its \"map\" section");
  check(boxedText.find("probe") == std::string::npos, "no box id is in the .gsdf");
  // The map the plain Bench wrote for the same graph is the boxed one's: boxes never reach it.
  check(textOf(bytesOf(plainExtras)) == companion, "the companion is byte for byte the plain Bench's");
  made.reset();
  return g_fail ? 1 : 0;
}

int extrasSectionsMode() {
  const fs::path dir = gsdf::testing::makeScratchDir("gsdf_bench_extras_sections_");
  // Odd spacing on purpose: a section is handed over as the file wrote it, character for character.
  const std::string scratch0 = "{ \"v\" :1,\n      \"list\" : [ 1,2 ] }";
  const std::string other = "{ \"keep\" :  [true,   null],\n \"n\": 1.50 }";
  const std::string scratch1 = "{\"v\": 2,\n   \"list\": [3, 4]}";

  // A companion made by the plain Bench (no extras registered yet), then given the two sections.
  const std::string a = (dir / "a.gsdf").string(), aExtras = (dir / "a.extras.json").string();
  fs::copy_file(fixture("with_notes.gsdf"), a);
  fs::copy_file(fixture("with_notes.extras.json"), aExtras);
  {
    GsdfDsp plain;
    check(plain.openFile(a).empty(), "with_notes.gsdf opens");
    std::string why;
    check(plain.save(&why), "the plain Bench saves: " + why);
  }
  std::string companion = textOf(bytesOf(aExtras));
  const std::string plainMap = memberText(companion, "map");
  check(!plainMap.empty(), "the plain Bench's companion holds its map");
  companion = bench::jsontext::withMember(companion, "scratch", scratch0, false);
  companion = bench::jsontext::withMember(companion, "other", other, false);
  writeText(aExtras, companion);
  const std::string otherFile = memberText(companion, "other");
  check(otherFile == other && memberText(companion, "scratch") == scratch0, "the fixture holds the sections as written");

  static SectionExtras ex;
  check(gsdf::registerBenchExtras(ex), "the scratch extra registers");
  ex.text = scratch1;
  gsdf::gfx::EditorHost host;
  GsdfDsp d;
  std::unique_ptr<gsdf::gfx::AudioProcessorEditor> made = d.createEditor(host);  // the window hands the extra its host
  check(ex.host != nullptr, "the extra is connected to a window");
  check(d.openFile(a).empty(), "a.gsdf opens with the extra registered");
  check(ex.opened.size() == 1 && ex.opened[0].size() == 1 && ex.opened[0][0].first == "scratch" &&
            ex.opened[0][0].second == scratch0,
        "opened: the extra got \"scratch\" and its exact text, and neither \"map\" nor an absent section");

  d.consumeStateDirty();
  check(!d.consumeStateDirty(), "the dirty flag is down");
  if (ex.host) ex.host->markChanged();
  check(d.consumeStateDirty(), "the extra's markChanged raises the dirty flag");

  auto checkFile = [&](const std::string& extrasPath, const std::string& what) {
    const std::string t = textOf(bytesOf(extrasPath));
    check(memberText(t, "map") == plainMap, what + ": \"map\" is the plain Bench's map text");
    check(memberText(t, "scratch") == scratch1, what + ": \"scratch\" is the extra's new text, exactly");
    check(memberText(t, "other") == otherFile, what + ": \"other\" is byte for byte");
    check(memberText(t, "idle").empty(), what + ": a claimed section the extra gave no text for is not made");
    check(gsdf::parseCommentedJson(t).ok, what + ": the companion is JSON");
    check(memberText(t, "private_gui") == "{\"x\": 1}", what + ": the fixture's own section is as it was");
  };
  std::string why;
  check(d.save(&why), "save: " + why);
  checkFile(aExtras, "saved");
  // Saved again with nothing changed: nothing moves.
  const std::string once = textOf(bytesOf(aExtras));
  check(d.save(&why) && textOf(bytesOf(aExtras)) == once, "saved again, the companion is byte for byte the same");

  const std::string b = (dir / "b.gsdf").string(), bExtras = (dir / "b.extras.json").string();
  ex.text = scratch1;
  check(d.saveAs(b, &why), "save as: " + why);
  checkFile(bExtras, "saved as");
  check(ex.opened.size() >= 2 && ex.opened.back().size() == 1 && ex.opened.back().back().second == scratch1,
        "save as: the extra is told what the new companion holds");

  const size_t before = ex.opened.size();
  GsdfDsp again;
  check(again.openFile(b).empty(), "b.gsdf reopens");
  check(ex.opened.size() == before + 1 && ex.opened.back().size() == 1 && ex.opened.back()[0].second == scratch1,
        "reopened, the extra receives the new text");

  // A file with no companion: an empty list.
  const std::string c = (dir / "c.gsdf").string();
  fs::copy_file(fixture("with_notes.gsdf"), c);
  GsdfDsp none;
  check(none.openFile(c).empty() && ex.opened.back().empty(), "no companion: the extra is opened with an empty list");
  made.reset();
  return g_fail ? 1 : 0;
}

// ── extras_audio: the extras' calls on the audio thread, the taps, setting writes and block peaks ─────────────────

// The window's side of BenchHost, for an extra bound to a Bench that has no window here.
struct DspHost final : gsdf::BenchHost {
  explicit DspHost(GsdfDsp& d) : dsp(d) {}
  void markChanged() override { dsp.markChanged(); }
  void showPage(int) override {}
  gsdf::BenchView view() const override { return {}; }
  const gsdf::ChainFile& chain() const override { return dsp.model(); }
  int addTap(const std::string& from) override { return dsp.addTap(from); }
  void removeTap(int id) override { dsp.removeTap(id); }
  float blockPeak(const std::string& id) override { return dsp.blockPeak(id); }
  GsdfDsp& dsp;
};

// A scratch extra that records what the audio calls are handed: the taps on "in", "in.sidechain" and the saturator's
// output, the BenchAudio fields; can replace the output with the saturator's tap; can write the gain's setting by id
// at one block. Recording allocates: this runs outside the audio guard.
struct AudioExtras final : gsdf::BenchExtras {
  float preferredHeight() const override { return 0.0f; }
  void attach(gsdf::gfx::Widget&, const gsdf::BenchView&) override {}
  void update(const gsdf::BenchView&) override {}
  void detach() override {}

  void bind(gsdf::BenchHost& h) {
    satTap = h.addTap("tanh_saturator");
    inTap = h.addTap("in");
    keyTap = h.addTap("in.sidechain");
  }
  void clear() {
    on = replace = false;
    setBlock = -1;
    blocks = 0;
    satL.clear(); satR.clear(); inL.clear(); inR.clear(); keyL.clear(); sidechainL.clear(); beforeSat.clear();
    rates.clear(); frames.clear(); maxFrames.clear(); latencies.clear(); satChannels.clear(); absent.clear();
    inBefore.clear();
    setOk = false;
  }

  void prepareAudio(double rate, int max, int channels) override { prepared = {rate, (double) max, (double) channels}; }
  // An extra that delays the output: the host must be told the graph's latency plus this (0: the output is the graph's in time).
  int addLatency = 0;
  int outputLatency() const override { return addLatency; }

  void beforeGraph(const gsdf::BenchAudio& a) override {
    if (!on) return;
    const size_t n = (size_t) a.frames;
    const float* in0 = a.tap(inTap, 0);
    if (in0) inBefore.insert(inBefore.end(), in0, in0 + n);
    const float* sat0 = a.tap(satTap, 0);
    if (sat0) beforeSat.insert(beforeSat.end(), sat0, sat0 + n);  // not run yet: silence
    if (setBlock >= 0 && blocks == (size_t) setBlock) setOk = a.setSetting(gainId, 0, setValue);
  }

  void afterGraph(gsdf::BenchAudio& a) override {
    if (!on) return;
    const size_t n = (size_t) a.frames;
    rates.push_back(a.sampleRate);
    frames.push_back(a.frames);
    maxFrames.push_back(a.maxFrames);
    latencies.push_back(a.latency);
    satChannels.push_back(a.tapChannels(satTap));
    absent.push_back(a.tap(9999, 0) == nullptr && a.tapChannels(9999) == 0);
    auto take = [&](Vec& to, const float* p) {
      if (p) to.insert(to.end(), p, p + n);
    };
    take(satL, a.tap(satTap, 0));
    take(satR, a.tap(satTap, 1));
    take(inL, a.tap(inTap, 0));
    take(inR, a.tap(inTap, 1));
    take(keyL, a.tap(keyTap, 0));
    if (a.sidechain.getNumChannels() > 0) take(sidechainL, a.sidechain.getChannelPointer(0));
    sidechainWidth = (int) a.sidechain.getNumChannels();
    if (replace)
      for (size_t c = 0; c < a.output.getNumChannels(); ++c)
        if (const float* t = a.tap(satTap, (int) c)) std::memcpy(a.output.getChannelPointer(c), t, n * sizeof(float));
    ++blocks;
  }

  bool on = false, replace = false, setOk = false;
  long setBlock = -1;
  float setValue = -12.0f;
  int satTap = -1, inTap = -1, keyTap = -1, sidechainWidth = 0;
  size_t blocks = 0;
  std::string gainId = "gain";
  std::vector<double> prepared;
  Vec satL, satR, inL, inR, keyL, sidechainL, beforeSat, inBefore;
  std::vector<double> rates;
  std::vector<int> frames, maxFrames, latencies, satChannels;
  std::vector<char> absent;
};

int extrasAudioMode(const gsdf::JsonValue& th) {
  static AudioExtras ex;
  check(gsdf::registerBenchExtras(ex), "the scratch extra registers");
  const fs::path dir = gsdf::testing::makeScratchDir("gsdf_bench_extras_audio_");
  const std::string testChain = fixture("test_chain.gsdf"), satOnly = (dir / "sat_only.gsdf").string();
  {  // the second Bench's file: the saturator at test_chain's own settings, wired straight to out
    GsdfDsp d;
    check(d.openFile(testChain).empty(), "test_chain.gsdf opens");
    const gsdf::ChainBlock* sat = bench::findBlock(d.model(), "tanh_saturator");
    check(sat != nullptr, "test_chain.gsdf has a block tanh_saturator");
    if (!sat) return 1;
    gsdf::ChainFile f;
    f.blocks.push_back(*sat);
    f.wires = {gsdf::ChainWire{"in", "tanh_saturator"}, gsdf::ChainWire{"tanh_saturator", "out"}};
    std::string why;
    check(gsdf::writeChainFile(satOnly, f, d.blockTypes(), &why), "sat_only.gsdf written: " + why);
  }
  const double level = gsdftest::thresholdList(th, "levels_dbfs")[1];  // -18 dBFS, the line-up level
  int cases = 0;
  for (double rate : gsdftest::thresholdList(th, "rates_hz"))
    for (double blockD : gsdftest::thresholdList(th, "block_sizes")) {
      const uint32_t block = (uint32_t) blockD;
      const std::string t = tag(rate, block);
      const Stim s = stimulus(th, rate, level, 0.25);
      const size_t total = s.l.size(), blocksInRun = (total + block - 1) / block;
      std::vector<int> expectFrames;
      for (size_t pos = 0; pos < total; pos += block) expectFrames.push_back((int) std::min<size_t>(block, total - pos));

      // The reference: a second Bench with the saturator wired straight to out. The extra is off for it.
      ex.clear();
      const Out ref = render(rate, block, 2, s.l, s.r, &s.key, opening(satOnly));

      // A run with the extra reading taps, the key routed; it changes nothing.
      auto bound = [&](bool replace, long setBlock) {
        return [&, replace, setBlock](ClapTestHost&, GsdfDsp& d) {
          if (!d.openFile(testChain).empty()) return false;
          static std::unique_ptr<DspHost> host;
          host.reset(new DspHost(d));
          ex.clear();
          ex.bind(*host);
          ex.on = true;
          ex.replace = replace;
          ex.setBlock = setBlock;
          return true;
        };
      };
      const Out plain = render(rate, block, 2, s.l, s.r, &s.key, opening(testChain));
      const Out tapped = render(rate, block, 2, s.l, s.r, &s.key, bound(false, -1));
      check(plain.ok && tapped.ok && ref.ok, t + ": the renders ran");
      check(sameBits(tapped, plain), t + ": taps read, the output is the plain Bench's bit for bit");
      check(ex.blocks == blocksInRun, t + ": the extra ran for every host block (" + std::to_string(ex.blocks) + ")");
      check(sameBits(ex.satL, ref.l) && sameBits(ex.satR, ref.r),
            t + ": the tap on the saturator's output is not what a Bench with it wired to out gives, bit for bit");
      check(!sameBits(ex.satL, tapped.l), t + ": the tap is the host's output (the premise: it is not)");
      check(sameBits(ex.inL, s.l) && sameBits(ex.inR, s.r) && sameBits(ex.inBefore, s.l),
            t + ": the tap on \"in\" is not the input (after and before the graph)");
      check(sameBits(ex.keyL, s.key) && sameBits(ex.sidechainL, s.key),
            t + ": the sidechain tap and BenchAudio::sidechain are not the key the host routed");
      check(std::all_of(ex.beforeSat.begin(), ex.beforeSat.end(), [](float v) { return v == 0.0f; }) &&
                ex.beforeSat.size() == total,
            t + ": a block's tap read before the graph ran is not silence");
      check(ex.frames == expectFrames, t + ": BenchAudio::frames is not each host block's length");
      check(std::all_of(ex.rates.begin(), ex.rates.end(), [&](double r) { return r == rate; }) &&
                std::all_of(ex.maxFrames.begin(), ex.maxFrames.end(), [&](int m) { return m == (int) block; }),
            t + ": sampleRate or maxFrames is not what the host prepared");
      check(plain.latency == 28 && std::all_of(ex.latencies.begin(), ex.latencies.end(), [&](int l) { return l == (int) plain.latency; }),
            t + ": BenchAudio::latency is not the graph's 28");
      ex.addLatency = 17;  // made up: the extra says its afterGraph delays the output 17 samples
      const Out later = render(rate, block, 2, s.l, s.r, &s.key, bound(false, -1));
      ex.addLatency = 0;
      check(later.ok && later.latency == 28 + 17 &&
                std::all_of(ex.latencies.begin(), ex.latencies.end(), [](int l) { return l == 28; }),
            t + ": an extra's outputLatency 17: the host is told " + std::to_string(later.latency) +
                " (graph 28 + 17), BenchAudio::latency stays the graph's");
      check(std::all_of(ex.satChannels.begin(), ex.satChannels.end(), [](int c) { return c == 2; }) &&
                std::all_of(ex.absent.begin(), ex.absent.end(), [](char c) { return c != 0; }),
            t + ": a tap's channels are not 2, or a tap that is not playing is not null");
      check(ex.prepared.size() == 3 && ex.prepared[0] == rate && ex.prepared[1] == (double) block && ex.prepared[2] == 2.0,
            t + ": prepareAudio was not told the rate, block and width");

      // No key routed: the sidechain is silence, with channels.
      const Out nokey = render(rate, block, 2, s.l, s.r, nullptr, bound(false, -1));
      check(nokey.ok && sameBits(ex.sidechainL, Vec(total, 0.0f)) && ex.sidechainWidth > 0,
            t + ": with no key routed the sidechain is not silence with channels");

      // The after call replaces the output: the host gets the saturator's tap, bit for bit what the second Bench plays.
      const Out replaced = render(rate, block, 2, s.l, s.r, &s.key, bound(true, -1));
      check(replaced.ok && sameBits(replaced.l, ref.l) && sameBits(replaced.r, ref.r),
            t + ": what the after call wrote is not what the host gets");

      // A setting written by id from the audio thread at block K moves the playing slot as the editor's write does.
      const long K = (long) blocksInRun / 2;
      const Out byId = render(rate, block, 2, s.l, s.r, &s.key, bound(false, K));
      const bool wrote = ex.setOk;
      float modelGain = 99.0f;
      const Out byEditor = render(
          rate, block, 2, s.l, s.r, &s.key, opening(testChain), [&](GsdfDsp& d, size_t pos) {
            if (pos == (size_t) K * block) d.setSetting("gain", 0, -12.0f);
            return true;
          });
      render(rate, block, 2, s.l, s.r, &s.key, bound(false, K), [&](GsdfDsp& d, size_t pos) {
        if (pos == (blocksInRun - 1) * block) modelGain = bench::findBlock(d.model(), "gain")->settings[0];
        return true;
      });
      check(wrote, t + ": setSetting by id said no");
      check(sameBits(byId, byEditor), t + ": a setting written by id is not the editor's write, bit for bit");
      check(!sameBits(byId, plain), t + ": the written setting did not move the sound");
      check(modelGain == 0.0f, t + ": the saved model moved (gain " + std::to_string(modelGain) + ")");
      ++cases;
    }
  std::printf("%d cases: a tap on the saturator's output is a Bench with it wired to out bit for bit; the after call's output "
              "is the host's; a setting written by id is the editor's; sidechain silent with no key\n", cases);

  // A key of no channels reaches the extra as silence with channels (the Bench's own two-block call, as the formats make
  // it), and the block peak is the largest sample of the block's output since it was last read.
  {
    ex.clear();
    GsdfDsp d;
    check(d.openFile(testChain).empty(), "test_chain.gsdf opens for the direct run");
    DspHost host(d);
    ex.bind(host);
    ex.on = true;
    gsdf::ProcessSpec spec;
    spec.sampleRate = 48000.0;
    spec.maximumBlockSize = 37;
    spec.numChannels = 2;
    d.prepare(spec);
    const Stim s = stimulus(th, 48000.0, level, 0.05);
    float peakSeen = 0.0f;
    Vec l(37), r(37);
    gsdf::AudioBlock<float> none;
    for (int b = 0; b < 4; ++b) {
      std::copy(s.l.begin() + b * 37, s.l.begin() + (b + 1) * 37, l.begin());
      std::copy(s.r.begin() + b * 37, s.r.begin() + (b + 1) * 37, r.begin());
      float* ch[2] = {l.data(), r.data()};
      gsdf::AudioBlock<float> io(ch, 2, 37);
      d.process(io, none, nullptr);
      d.collect();
    }
    for (float v : ex.satL) peakSeen = std::max(peakSeen, std::fabs(v));
    for (float v : ex.satR) peakSeen = std::max(peakSeen, std::fabs(v));
    check(ex.sidechainWidth > 0 && sameBits(ex.sidechainL, Vec(4 * 37, 0.0f)),
          "a key with no channels is not silence with channels");
    d.gatherPeaks();  // the editor's tick: the one reader of the peaks
    check(peakSeen > 0.0f && d.blockPeak("tanh_saturator") == peakSeen,
          "the saturator's block peak is not the largest sample of its output");
    check(d.blockPeak("tanh_saturator") == peakSeen, "reading the block peak twice gives the same value (one reader collects)");
    d.gatherPeaks();
    check(d.blockPeak("tanh_saturator") == 0.0f, "the block peak is not read and reset by the tick");
    check(d.blockPeak("no such block") == 0.0f, "a block that is not there has a peak");
    check(d.addTap("no such block") == -1 && !d.refusal().empty(), "a tap on a block that is not there is not refused");
    std::printf("direct run: key of no channels is silence with channels; block peak %g read once, then 0\n", peakSeen);
  }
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
  else if (mode == "note_save") rc = noteSaveMode();
  else if (mode == "note_session") rc = noteSessionMode();
  else if (mode == "note_undo") rc = noteUndoMode();
  else if (mode == "map_bad_companion") rc = mapBadCompanionMode();
  else if (mode == "map_renamed") rc = mapRenamedMode();
  else if (mode == "undo_steps") rc = undoStepsMode(th);
  else if (mode == "undo_limit") rc = undoLimitMode();
  else if (mode == "undo_reset") rc = undoResetMode();
  else if (mode == "tidy") rc = tidyMode();
  else if (mode == "copy_paste") rc = copyPasteMode();
  else if (mode == "paste_refuse") rc = pasteRefuseMode();
  else if (mode == "duplicate") rc = duplicateMode(th);
  else if (mode == "cut") rc = cutMode();
  else if (mode == "extras_sections") rc = extrasSectionsMode();
  else if (mode == "extras_audio") rc = extrasAudioMode(th);
  else if (mode == "extras_gsdf") rc = extrasGsdfMode();
  else std::fprintf(stderr, "unknown mode %s\n", mode.c_str());
  std::printf("%s %s (%d failures)\n", mode.c_str(), rc == 0 ? "PASSED" : "FAILED", g_fail);
  return rc;
}
