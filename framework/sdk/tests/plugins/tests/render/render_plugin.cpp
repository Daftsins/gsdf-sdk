// One render of a test plugin through the real CLAP wrapper, written to a file: the driver of the render hashes
// (tests/checks/check_render_hashes.py) and of the null check (tests/checks/check_null.py). Compiled with ONE
// plugin's source and the shared test host (tests/render/tests.cmake: gsdftest_render_test, gsdftest_render_instrument,
// gsdftest_render_bench; tests/apply/tests.cmake: gsdftest_render_apply).
//
//   render_plugin --thresholds <json> --rate R --block B --quality live|offline --seconds S --out <file.f32>
//                 [--param i=v]... [--key burst] [--midi <file.mid>] [--in <file.f32>] [--stimulus-out <file.f32>]
//                 [--chain <file.gsdf>]      (GSDF_RENDER_BENCH: the Bench's build)
//                 [--voices-out <file.f32>]  (GSDF_RENDER_VOICES: the instrument's build)
//
// The plugin is opened, told its quality (setOffline) before activate(rate, 1, block), and every --param (index =
// row of the plugin's table, v = plain value) lands as a ParamEvent at offset 0 of block 0. An effect is fed
// goldenInput (golden_io.h) at -18 dBFS, repeated end to end to fill S seconds, or with --in the file's first S
// seconds; --stimulus-out writes what it was fed. With --midi, the file's notes go in as MIDI events at their frames
// and no audio goes in (an instrument has no input). --key burst sends burstKey (duck_burst.h) on both key channels.
//
// The Bench's build: --chain opens the file through the Bench's file hook (loadFile("chain", path)) before activate,
// which plays it with no crossover; a file it refuses prints `refused: <the Bench's words>` and exits 3.
// The instrument's build: --voices-out runs a second GsdfDsp directly through processVoices (the players and their
// levels, what comes before the instrument's effects) with the same MIDI in the same blocks at the same settings,
// and writes their sum.
//
// Every file is raw interleaved stereo float32, little-endian (golden_io.h's format); stdout says `latency N`, what
// the plugin reports after activate.
#if defined(GSDF_RENDER_BENCH)
// Included, not linked beside, so the driver reaches the Bench's own file hook (bench_test.cpp's pattern).
#include "../../../../tools/bench/plugin.cpp"
#elif defined(GSDF_RENDER_VOICES)
// Included, not linked beside, so the driver can run a second GsdfDsp of the instrument directly.
#include "../../test_instrument/plugin.cpp"
#endif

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
  std::string thresholds, quality, out, key, midi, in, stimulusOut, chain, voicesOut;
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
    else if (k == "--in") a.in = v;
    else if (k == "--stimulus-out") a.stimulusOut = v;
#if defined(GSDF_RENDER_BENCH)
    else if (k == "--chain") a.chain = v;
#endif
#if defined(GSDF_RENDER_VOICES)
    else if (k == "--voices-out") a.voicesOut = v;
#endif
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
  if (!a.midi.empty() && (!a.in.empty() || !a.stimulusOut.empty())) fail("--midi feeds no audio: no --in or --stimulus-out");
  if (!a.voicesOut.empty() && a.midi.empty()) fail("--voices-out needs --midi");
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

// Interleaved stereo float32: the first `total` frames of the file into l and r; fails when it holds fewer.
void readStereo(const std::string& path, size_t total, std::vector<float>& l, std::vector<float>& r) {
  std::vector<float> inter(2 * total);
  std::FILE* f = std::fopen(path.c_str(), "rb");
  if (!f) fail("cannot read " + path);
  const size_t got = std::fread(inter.data(), sizeof(float), inter.size(), f);
  std::fclose(f);
  if (got != inter.size()) fail(path + " holds fewer than " + std::to_string(total) + " stereo frames");
  for (size_t i = 0; i < total; ++i) {
    l[i] = inter[2 * i];
    r[i] = inter[2 * i + 1];
  }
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

#if defined(GSDF_RENDER_VOICES)
// The instrument's voices alone: a second GsdfDsp prepared as the wrapper prepares it (clap_wrapper.h prepareDsp)
// and run through processVoices with the controls at the plain values the --params leave them at.
struct Voices {
  GsdfDsp dsp;
  std::vector<float> p;
  Voices(double rate, size_t block, bool offline, const std::vector<ParamEvent>& params) {
    for (size_t i = 0; i < (size_t) GSDF_NUM_PARAMS; ++i) p.push_back(kParamTable[i].defaultValue);
    for (const ParamEvent& e : params)
      if (e.index < p.size()) p[e.index] = (float) e.value;
    gsdf::ProcessSpec spec;
    spec.sampleRate = rate;
    spec.maximumBlockSize = (uint32_t) block;
    spec.numChannels = 2;
    spec.offline = offline;
    dsp.prepare(spec);
  }
  void block(float* const* out, uint32_t n, const MidiEvent* ev, uint32_t nev, bool offline) {
    for (int c = 0; c < 2; ++c) std::fill(out[c], out[c] + n, 0.0f);  // the wrapper silences an instrument's output
    gsdf::AudioBlock<float> io(const_cast<float**>(out), 2, n);
    gsdf::AudioBlock<float> noKey;
    gsdf::MidiBuffer midi, midiOut;
    for (uint32_t i = 0; i < nev; ++i)
      midi.addEvent(gsdf::MidiMessage(ev[i].bytes[0], ev[i].bytes[1], ev[i].bytes[2]), (int) ev[i].offset);
    gsdf::ProcessContext ctx{io, nullptr, 0, noKey, midi, midiOut};
    ctx.offline = offline;
    dsp.processVoices(ctx, p.data());
  }
};
#endif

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
#if defined(GSDF_RENDER_BENCH)
  if (!a.chain.empty()) {
    GsdfDsp& bench = gsdf::clapwrap::self(host.plugin())->dsp;
    bench.loadFile("chain", a.chain.c_str());
    if (!bench.isOpen() || !bench.refusal().empty()) {
      std::printf("refused: %s\n", bench.refusal().c_str());
      host.close();
      return 3;
    }
  }
#endif
  if (!host.activate(a.rate, 1, (uint32_t) B) || !host.startProcessing()) fail("cannot activate the plugin");
  const uint32_t latency = host.latency();

  // The input: goldenInput at -18 dBFS peak (EBU R68 line-up, thresholds levels_dbfs), end to end; or the file's.
  std::vector<float> inL(total, 0.0f), inR(total, 0.0f);
  if (!a.in.empty()) {
    readStereo(a.in, total, inL, inR);
  } else if (a.midi.empty()) {
    std::vector<float> l, r;
    gsdftest::goldenInput(th, a.rate, gsdftest::thresholdList(th, "levels_dbfs").at(1), l, r);
    for (size_t i = 0; i < total; ++i) {
      inL[i] = l[i % l.size()];
      inR[i] = r[i % r.size()];
    }
  }
  if (!a.stimulusOut.empty()) writeStereo(a.stimulusOut, inL, inR);
  std::vector<float> key;
  if (a.key == "burst") key = gsdftest::burstKey(total, a.rate, gsdftest::threshold(th, "tone_hz"));
  std::vector<TimedMidi> midi;
  if (!a.midi.empty()) midi = loadMidi(a.midi, a.rate);
#if defined(GSDF_RENDER_VOICES)
  std::unique_ptr<Voices> voices;
  std::vector<float> vL, vR;
  if (!a.voicesOut.empty()) {
    voices.reset(new Voices(a.rate, B, offline, a.params));
    vL.assign(total, 0.0f);
    vR.assign(total, 0.0f);
  }
#endif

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
#if defined(GSDF_RENDER_VOICES)
      if (voices) {
        float* v[2] = {vL.data() + pos, vR.data() + pos};
        voices->block(v, n, bm.get(), nm, offline);
      }
#endif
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
#if defined(GSDF_RENDER_VOICES)
  if (voices) writeStereo(a.voicesOut, vL, vR);
#endif
  std::printf("latency %u\n", latency);
  return 0;
}
