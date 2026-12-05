// The reference recordings, re-rendered from the SDK classes (gsdf::Gain, SidechainDucker,
// OversampledTanhSaturator, SawLadderSynth, PolySampler).
//   gsdftest_golden check <tests/golden> <thresholds.json> <name/vN>
//   gsdftest_golden write-missing <tests/golden> <thresholds.json>
//   gsdftest_golden selftest <tests/golden> <thresholds.json>
// The folder names (gain/v1, ...) are the keys of the protected manifest.json; they stay as recorded.
// Files are raw little-endian float32, interleaved stereo (both macOS slices are little-endian).
#include <gsdf/testing/scratch_dir.h>
#include <gsdf/ducker.h>
#include <gsdf/instruments.h>
#include <gsdf/shaping.h>
#include <gsdf/tanh_saturator.h>
#include "tests/thresholds_read.h"
#include "tests/helpers/class_adapters.h"
#include "tests/helpers/duck_burst.h"
#include "tests/helpers/golden_io.h"
#include "tests/helpers/render_blocks.h"
#include "tests/helpers/note_render.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using namespace gsdftest;

namespace {

template <class M>
int latencyOf() {
  M m;
  gsdf::ProcessSpec s;
  s.sampleRate = 48000.0;
  s.maximumBlockSize = 128;
  m.prepare(s);
  return m.latencySamples();
}

// Interleaved stereo. Left: sweep. Right: tone_hz (AES17). Both at peak `levelDb`.
template <class M>
std::vector<float> renderOne(const gsdf::JsonValue& th, double rate, double levelDb, bool offline, const Spec& sp,
                             size_t block) {
  std::vector<float> l, r;
  goldenInput(th, rate, levelDb, l, r);
  const size_t N = l.size();
  std::vector<ParamStep> sched;
  for (auto& s : sp.schedule) sched.push_back({(size_t) std::llround(s.first * rate), s.second});
  M m;
  gsdf::ProcessSpec ps;
  ps.sampleRate = rate;
  ps.maximumBlockSize = 8192;
  ps.offline = offline;
  m.prepare(ps);
  renderModule(m, l, r, block, sched);
  std::vector<float> out(2 * N);
  for (size_t i = 0; i < N; ++i) out[2 * i] = l[i], out[2 * i + 1] = r[i];
  return out;
}

// A keyed module: the main input is the usual stimulus; the key is the burst train
// (duck_burst.h) at 0 dBFS, both channels, whatever the main level is.
template <class M>
std::vector<float> renderKeyed(const gsdf::JsonValue& th, double rate, double levelDb, bool offline, const Spec& sp,
                               size_t block) {
  std::vector<float> l, r;
  goldenInput(th, rate, levelDb, l, r);
  const size_t N = l.size();
  auto kl = burstKey(N, rate, gsdftest::threshold(th, "tone_hz"));
  auto kr = kl;
  std::vector<ParamStep> sched;
  for (auto& s : sp.schedule) sched.push_back({(size_t) std::llround(s.first * rate), s.second});
  M m;
  gsdf::ProcessSpec ps;
  ps.sampleRate = rate;
  ps.maximumBlockSize = 8192;
  ps.offline = offline;
  m.prepare(ps);
  renderModuleKeyed(m, l, r, kl, kr, block, sched);
  std::vector<float> out(2 * N);
  for (size_t i = 0; i < N; ++i) out[2 * i] = l[i], out[2 * i + 1] = r[i];
  return out;
}

// A module that plays notes. It takes no audio input; the render is a fixed timeline played at
// the patch's defaults (the first schedule row of golden.json), 1.6 s, the level as a velocity
// (note_render.h velocityFor):
//   a C4-E4-G4 chord from 0.1 s to 0.6 s, A4 from 0.7 s to 1.2 s, a bend to 16383 at 0.9 s, CC1 127 at 1.0 s.
template <class M, typename M::Settings (*From)(const float*)>
std::vector<float> renderNoteTimeline(const gsdf::JsonValue&, double rate, double levelDb, bool, const Spec& sp, size_t block) {
  const int vel = velocityFor(levelDb);
  std::vector<NoteEvent> ev;
  for (int n : {60, 64, 67}) ev.push_back({atSeconds(0.1, rate), gsdf::MidiMessage::noteOn(0, n, vel)});
  for (int n : {60, 64, 67}) ev.push_back({atSeconds(0.6, rate), gsdf::MidiMessage::noteOff(0, n)});
  ev.push_back({atSeconds(0.7, rate), gsdf::MidiMessage::noteOn(0, 69, vel)});
  ev.push_back({atSeconds(0.9, rate), gsdf::MidiMessage::pitchBend(0, 16383)});
  ev.push_back({atSeconds(1.0, rate), gsdf::MidiMessage::controlChange(0, 1, 127)});
  ev.push_back({atSeconds(1.2, rate), gsdf::MidiMessage::noteOff(0, 69)});
  auto m = std::make_unique<M>();
  const typename M::Settings st = From(sp.schedule.at(0).second.data());
  prepareModule(*m, rate, st);
  const Stereo s = renderNotes(*m, atSeconds(1.6, rate), block, ev, st);
  std::vector<float> out(2 * s.l.size());
  for (size_t i = 0; i < s.l.size(); ++i) out[2 * i] = s.l[i], out[2 * i + 1] = s.r[i];
  return out;
}

// What each SDK class does for one recorded schedule row, as the recordings were made: the row adapters
// of tests/helpers/class_adapters.h for the effects; the two players take their rows as Settings.
// synth/v1: rows voices, attack, decay, sustain, release, cutoff, resonance, bend range, level (dB).
gsdf::SawLadderSynth::Settings synthSettings(const float* p) { return {p[0], p[1], p[2], p[3], p[4], p[5], p[6], p[7], p[8]}; }
// sampler/v1: rows voices, attack, release, tune, bend range, level (dB).
gsdf::PolySampler::Settings samplerSettings(const float* p) { return {p[0], p[1], p[2], p[3], p[4], p[5]}; }

struct Mod {
  const char* id;  // name/vN, also the folder under tests/golden
  int (*latency)();
  std::vector<float> (*render)(const gsdf::JsonValue&, double, double, bool, const Spec&, size_t);
};

const std::vector<Mod>& mods() {
  static const std::vector<Mod> m = {
      {"gain/v1", latencyOf<GainRow>, renderOne<GainRow>},
      {"gain/v2", latencyOf<FaderRow>, renderOne<FaderRow>},
      {"shape/v1", latencyOf<ShapeRow>, renderOne<ShapeRow>},
      {"duck/v1", latencyOf<DuckRow>, renderKeyed<DuckRow>},
      {"synth/v1", latencyOf<gsdf::SawLadderSynth>, renderNoteTimeline<gsdf::SawLadderSynth, synthSettings>},
      {"sampler/v1", latencyOf<gsdf::PolySampler>, renderNoteTimeline<gsdf::PolySampler, samplerSettings>},
  };
  return m;
}

struct Filter {
  bool on = false;
  double rate = 0, level = 0;
};

// Every sample within float_rel_eps x max|golden| at the same index, at every block size.
// No gain or offset is fitted: latency comes from the spec (golden.json), never searched for.
bool check(const fs::path& root, const gsdf::JsonValue& th, const Mod& mod, const Filter& flt = {}) {
  Spec sp;
  const fs::path dir = root / mod.id;
  if (!parseSpec(dir / "golden.json", sp)) { std::fprintf(stderr, "%s: cannot read golden.json\n", mod.id); return false; }
  if (mod.latency() != sp.latency) {
    std::fprintf(stderr, "%s: latency %d, golden.json says %d\n", mod.id, mod.latency(), sp.latency);
    return false;
  }
  const double eps = gsdftest::threshold(th, "float_rel_eps");
  bool ok = true;
  std::vector<std::string> quals = sp.qualities;
  if (quals.empty()) quals.push_back("");
  for (const auto& q : quals)
    for (double rate : gsdftest::thresholdList(th, "rates_hz"))
      for (double lv : gsdftest::thresholdList(th, "levels_dbfs")) {
        if (flt.on && (flt.rate != rate || flt.level != lv)) continue;
        const std::string name = fileName(q, rate, lv);
        std::vector<float> gold;
        if (!readF32(dir / name, gold)) { std::fprintf(stderr, "%s/%s: missing\n", mod.id, name.c_str()); ok = false; continue; }
        double peak = 0;
        for (float g : gold) peak = std::max(peak, (double) std::fabs(g));
        double worstRatio = 0;
        for (double bd : gsdftest::thresholdList(th, "block_sizes")) {
          auto out = mod.render(th, rate, lv, q == "offline", sp, (size_t) bd);
          if (out.size() != gold.size()) { std::fprintf(stderr, "%s/%s: length differs\n", mod.id, name.c_str()); ok = false; break; }
          for (size_t i = 0; i < out.size(); ++i) {
            const double e = std::fabs((double) out[i] - (double) gold[i]);
            if (peak == 0.0) { if (e != 0.0) { worstRatio = 1e9; } }
            else worstRatio = std::max(worstRatio, e / (eps * peak));
          }
        }
        std::printf("%s/%s worst error / tolerance = %.4g\n", mod.id, name.c_str(), worstRatio);
        if (worstRatio > 1.0) { std::fprintf(stderr, "%s/%s: outside tolerance\n", mod.id, name.c_str()); ok = false; }
      }
  return ok;
}

// Writes only files that do not exist; an existing file is never opened for writing.
bool writeMissing(const fs::path& root, const gsdf::JsonValue& th, bool needJson) {
  const auto blocks = gsdftest::thresholdList(th, "block_sizes");
  const size_t block = (size_t) blocks.back();  // any block size renders the same; the check proves it
  for (const auto& mod : mods()) {
    Spec sp;
    const fs::path dir = root / mod.id;
    if (!parseSpec(dir / "golden.json", sp)) {
      if (needJson) { std::fprintf(stderr, "%s: no golden.json\n", mod.id); return false; }
      continue;
    }
    std::vector<std::string> quals = sp.qualities;
    if (quals.empty()) quals.push_back("");
    for (const auto& q : quals)
      for (double rate : gsdftest::thresholdList(th, "rates_hz"))
        for (double lv : gsdftest::thresholdList(th, "levels_dbfs")) {
          const fs::path f = dir / fileName(q, rate, lv);
          if (fs::exists(f)) { std::printf("kept %s/%s\n", mod.id, f.filename().string().c_str()); continue; }
          auto out = mod.render(th, rate, lv, q == "offline", sp, block);
          std::ofstream o(f, std::ios::binary);
          o.write((const char*) out.data(), (std::streamsize) (out.size() * sizeof(float)));
          std::printf("wrote %s/%s\n", mod.id, f.filename().string().c_str());
        }
  }
  return true;
}

bool selftest(const fs::path& root, const gsdf::JsonValue& th) {
  const Mod& mod = mods()[0];  // gain/v1
  const double rate = 48000, lv = -18;
  const std::string name = fileName("", rate, lv);
  const fs::path tmp = gsdf::testing::makeScratchDir("gsdftest_golden_selftest_");
  const fs::path dir = tmp / mod.id;
  fs::create_directories(dir);
  fs::copy_file(root / mod.id / "golden.json", dir / "golden.json");
  fs::copy_file(root / mod.id / name, dir / name);
  Filter one{true, rate, lv};
  bool ok = true;
  if (!check(tmp, th, mod, one)) { std::fprintf(stderr, "selftest: the unperturbed copy must pass\n"); ok = false; }
  std::vector<float> g;
  readF32(dir / name, g);
  size_t at = 0;
  for (size_t i = 0; i < g.size(); ++i) if (std::fabs(g[i]) > std::fabs(g[at])) at = i;
  const double tol = gsdftest::threshold(th, "float_rel_eps") * std::fabs(g[at]);
  g[at] += (float) (2.0 * tol);
  {
    std::ofstream o(dir / name, std::ios::binary);
    o.write((const char*) g.data(), (std::streamsize) (g.size() * sizeof(float)));
  }
  if (check(tmp, th, mod, one)) { std::fprintf(stderr, "selftest: a sample off by 2 x tolerance must fail\n"); ok = false; }
  const std::string before = readText(dir / name);
  writeMissing(tmp, th, false);
  if (readText(dir / name) != before) { std::fprintf(stderr, "selftest: write-missing changed an existing file\n"); ok = false; }
  fs::remove_all(tmp);
  std::printf("selftest %s\n", ok ? "ok" : "FAILED");
  return ok;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 4) { std::fprintf(stderr, "usage: gsdftest_golden check|write-missing|selftest <golden dir> <thresholds> [name/vN]\n"); return 2; }
  const std::string cmd = argv[1];
  const fs::path root = argv[2];
  gsdf::JsonValue th = gsdftest::loadThresholds(argv[3]);
  if (cmd == "write-missing") return writeMissing(root, th, true) ? 0 : 1;
  if (cmd == "selftest") return selftest(root, th) ? 0 : 1;
  if (cmd == "check" && argc >= 5)
    for (const auto& m : mods()) if (std::string(m.id) == argv[4]) return check(root, th, m) ? 0 : 1;
  std::fprintf(stderr, "unknown command or module\n");
  return 2;
}
