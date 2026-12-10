// One render of a test plugin through the real CLAP wrapper, written to a file: the driver of the render hashes
// (tests/checks/check_render_hashes.py). Compiled with ONE plugin's source linked beside it and the shared test host
// (tests/render/tests.cmake: gsdftest_render_test, gsdftest_render_instrument).
//
//   render_plugin --thresholds <json> --rate R --block B --quality live|offline --seconds S --out <file.f32>
//                 [--param i=v]... [--key burst] [--midi <file.mid>]
//
// The plugin is opened, told its quality (setOffline) before activate(rate, 1, block), and every --param (index =
// row of the plugin's table, v = plain value) lands as a ParamEvent at offset 0 of block 0. An effect is fed
// goldenInput (golden_io.h) at -18 dBFS, repeated end to end to fill S seconds. With --midi, the file's notes go in
// as MIDI events at their frames and no audio goes in (an instrument has no input). --key burst sends burstKey
// (duck_burst.h) on both key channels.
//
// The output file is raw interleaved stereo float32, little-endian (golden_io.h's format); stdout says `latency N`,
// what the plugin reports after activate.
#include <gsdf/midi_file.h>
#include <gsdf/testing/clap_test_host.h>

#include "tests/helpers/duck_burst.h"
#include "tests/helpers/golden_io.h"
#include "tests/thresholds_read.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

using gsdf::testing::ClapTestHost;
using gsdf::testing::MidiEvent;
using gsdf::testing::ParamEvent;

namespace {

[[noreturn]] void fail(const std::string& what) {
  std::fprintf(stderr, "render_plugin: %s\n", what.c_str());
  std::exit(2);
}

struct Args {
  std::string thresholds, quality, out, key, midi;
  double rate = 0.0, seconds = 0.0;
  size_t block = 0;
  std::vector<ParamEvent> params;
};

Args parse(int argc, char** argv) {
  Args a;
  for (int i = 1; i < argc; ++i) {
    const std::string k = argv[i];
    if (i + 1 >= argc) fail("missing value after " + k);
    const std::string v = argv[++i];
    if (k == "--thresholds") a.thresholds = v;
    else if (k == "--rate") a.rate = std::atof(v.c_str());
    else if (k == "--block") a.block = (size_t) std::atol(v.c_str());
    else if (k == "--quality") a.quality = v;
    else if (k == "--seconds") a.seconds = std::atof(v.c_str());
    else if (k == "--out") a.out = v;
    else if (k == "--key") a.key = v;
    else if (k == "--midi") a.midi = v;
    else if (k == "--param") {
      const size_t eq = v.find('=');
      if (eq == std::string::npos) fail("--param wants i=v, got " + v);
      a.params.push_back({0, (uint32_t) std::atoi(v.substr(0, eq).c_str()), std::atof(v.c_str() + eq + 1)});
    } else fail("unknown argument " + k);
  }
  if (a.thresholds.empty() || a.out.empty() || a.rate <= 0.0 || a.block == 0 || a.seconds <= 0.0)
    fail("needs --thresholds, --rate, --block, --seconds and --out");
  if (a.quality != "live" && a.quality != "offline") fail("--quality is live or offline");
  if (!a.key.empty() && a.key != "burst") fail("--key knows only burst");
  if (a.params.size() > ClapTestHost::kMaxEvents) fail("too many --param");
  return a;
}

// The file's channel messages at their frames: ticks through the file's own tempo map (tickToSeconds), rounded to
// the nearest sample, every track merged in time order (one tick keeps the file's order).
struct TimedMidi {
  size_t at;
  gsdf::MidiMessage msg;
};
std::vector<TimedMidi> loadMidi(const std::string& path, double rate) {
  gsdf::MidiFileData file;
  if (!gsdf::readMidiFile(path.c_str(), &file)) fail("cannot read " + path);
  std::vector<TimedMidi> ev;
  for (const gsdf::MidiTrack& t : file.tracks)
    for (const gsdf::MidiFileEvent& e : t.events)
      ev.push_back({(size_t) std::llround(file.tickToSeconds(e.tick) * rate), e.message});
  std::stable_sort(ev.begin(), ev.end(), [](const TimedMidi& x, const TimedMidi& y) { return x.at < y.at; });
  return ev;
}

void writeStereo(const std::string& path, const std::vector<float>& l, const std::vector<float>& r) {
  std::vector<float> inter(2 * l.size());
  for (size_t i = 0; i < l.size(); ++i) {
    inter[2 * i] = l[i];
    inter[2 * i + 1] = r[i];
  }
  std::FILE* f = std::fopen(path.c_str(), "wb");
  if (!f || std::fwrite(inter.data(), sizeof(float), inter.size(), f) != inter.size()) fail("cannot write " + path);
  std::fclose(f);
}

}  // namespace

int main(int argc, char** argv) {
  const Args a = parse(argc, argv);
  const gsdf::JsonValue th = gsdftest::loadThresholds(a.thresholds);
  const size_t total = (size_t) std::llround(a.seconds * a.rate);
  const size_t B = a.block;
  const bool offline = a.quality == "offline";

  ClapTestHost host;
  if (!host.open()) fail("cannot open the plugin");
  if (!host.setOffline(offline)) fail("the plugin refuses its render quality");
  if (!host.activate(a.rate, 1, (uint32_t) B) || !host.startProcessing()) fail("cannot activate the plugin");
  const uint32_t latency = host.latency();

  // The input: goldenInput at -18 dBFS peak (EBU R68 line-up, thresholds levels_dbfs), end to end.
  std::vector<float> inL(total, 0.0f), inR(total, 0.0f);
  if (a.midi.empty()) {
    std::vector<float> l, r;
    gsdftest::goldenInput(th, a.rate, gsdftest::thresholdList(th, "levels_dbfs").at(1), l, r);
    for (size_t i = 0; i < total; ++i) {
      inL[i] = l[i % l.size()];
      inR[i] = r[i % r.size()];
    }
  }
  std::vector<float> key;
  if (a.key == "burst") key = gsdftest::burstKey(total, a.rate, gsdftest::threshold(th, "tone_hz"));
  std::vector<TimedMidi> midi;
  if (!a.midi.empty()) midi = loadMidi(a.midi, a.rate);

  std::vector<float> outL(total, 0.0f), outR(total, 0.0f);
  auto bm = std::make_unique<MidiEvent[]>(ClapTestHost::kMaxEvents);
  size_t next = 0;
  for (size_t pos = 0; pos < total; pos += B) {
    const uint32_t n = (uint32_t) std::min(B, total - pos);
    float* in[2] = {inL.data() + pos, inR.data() + pos};
    float* out[2] = {outL.data() + pos, outR.data() + pos};
    const ParamEvent* pe = pos == 0 && !a.params.empty() ? a.params.data() : nullptr;
    const uint32_t np = pos == 0 ? (uint32_t) a.params.size() : 0u;
    bool ok;
    if (!a.midi.empty()) {
      uint32_t nm = 0;
      while (next < midi.size() && midi[next].at < pos + n) {
        const TimedMidi& e = midi[next++];
        if (e.at < pos || nm >= ClapTestHost::kMaxEvents) continue;
        bm[nm++] = {(uint32_t) (e.at - pos),
                    {(uint8_t) e.msg.getRawStatus(), (uint8_t) e.msg.getRawData1(), (uint8_t) e.msg.getRawData2()}};
      }
      ok = host.process(nullptr, out, 2, n, pe, np, bm.get(), nm);
    } else if (!key.empty()) {
      const float* k[2] = {key.data() + pos, key.data() + pos};
      ok = host.process(in, out, 2, n, pe, np, k, 2);
    } else {
      ok = host.process(in, out, 2, n, pe, np);
    }
    if (!ok) fail("process failed at sample " + std::to_string(pos));
  }
  host.stopProcessing();
  host.close();

  writeStereo(a.out, outL, outR);
  std::printf("latency %u\n", latency);
  return 0;
}
