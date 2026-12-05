// The test instrument (plan 03-04), one source built three ways (tests/instrument/tests.cmake):
//
//   gsdftest_instrument_test      the plugin's source with its CLAP entry, played through the real wrapper
//       instrument_test render <thresholds.json> <test_phrase.mid>
//       instrument_test listen <thresholds.json> <test_phrase.mid> <out dir>      (not a ctest: WAVs to listen to)
//   gsdftest_instrument_dsp_test  GSDF_TEST_DSP_ONLY: no formats header, the plugin's GsdfDsp driven directly
//       instrument_test bend_wheel <thresholds.json>
//       instrument_test file <thresholds.json>
//   gsdftest_instrument_rt        with the audio-thread guard (macOS)
//       instrument_test rt <thresholds.json> <test_phrase.mid> [planted]
//
// Rates, block sizes and tolerances come from tests/thresholds.json, never repeated here.
#include <gsdf/testing/scratch_dir.h>
#include "test_instrument/plugin.cpp"

#include <gsdf/midi_file.h>
#include <gsdf/wav.h>

#include "tests/thresholds_read.h"
#include "tests/helpers/note_render.h"

#if !defined(GSDF_TEST_DSP_ONLY)
#include <gsdf/testing/clap_test_host.h>
#endif
#if defined(INSTRUMENT_TEST_RT)
#include <dlfcn.h>
#include <gsdf/testing/rtguard.h>
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace {
using namespace gsdftest;
namespace fs = std::filesystem;

int gFails = 0;
void check(bool ok, const std::string& what) {
  if (ok) return;
  if (++gFails <= 40) std::printf("FAIL %s\n", what.c_str());
}
std::string tag(double rate, size_t block, const std::string& more = "") {
  return std::to_string((int) rate) + " Hz, block " + std::to_string(block) + (more.empty() ? "" : ", " + more);
}

// ---- The plugin's controls, by id (the parameter table is the order) -------------------------
size_t paramIndex(const char* id) {
  for (size_t i = 0; i < (size_t) GSDF_NUM_PARAMS; ++i)
    if (std::strcmp(kParamTable[i].id, id) == 0) return i;
  std::printf("FAIL the plugin has no control '%s'\n", id);
  std::exit(2);
}
double patchDefault(const char* id) { return kParamTable[paramIndex(id)].defaultValue; }

// ---- The phrase: test_phrase.mid as timed MIDI at a rate ---------------------------------------------------------
// Ticks become samples through the file's own tempo map (MidiFileData::tickToSeconds), rounded to the nearest
// sample. Events on one tick keep the file's order (the note-off before the note-on of the re-struck key).
std::vector<NoteEvent> loadPhrase(const std::string& path, double rate) {
  gsdf::MidiFileData file;
  if (!gsdf::readMidiFile(path.c_str(), &file) || file.tracks.empty()) {
    std::printf("FAIL cannot read %s\n", path.c_str());
    std::exit(2);
  }
  std::vector<NoteEvent> ev;
  for (const gsdf::MidiFileEvent& e : file.tracks[0].events) ev.push_back({atSeconds(file.tickToSeconds(e.tick), rate), e.message});
  return ev;
}

// The last note-off of the phrase, in samples: 6.0 s by the file's design (tools/make_test_midi.cpp item 8).
size_t lastNoteOff(const std::vector<NoteEvent>& ev) {
  size_t at = 0;
  for (const NoteEvent& e : ev)
    if (e.msg.isNoteOff()) at = std::max(at, e.at);
  return at;
}

// A mono sine written as a 32-bit float WAV at 44.1 kHz (the SDK sampler example's demo rate), `seconds` long.
std::string writeSine(const fs::path& dir, const std::string& name, double hz, double seconds) {
  const uint32_t fileRate = 44100;
  std::vector<float> x((size_t) std::llround(seconds * fileRate));
  for (size_t i = 0; i < x.size(); ++i) x[i] = (float) (0.5 * std::sin(2.0 * M_PI * hz * (double) i / fileRate));
  const std::string path = (dir / name).string();
  gsdf::writeWav(path.c_str(), x.data(), x.size(), 1, fileRate);
  return path;
}

#if !defined(GSDF_TEST_DSP_ONLY)
// ---- The plugin through the real CLAP wrapper --------------------------------------------------------------------
using gsdf::testing::ClapTestHost;
using gsdf::testing::MidiEvent;
using gsdf::testing::ParamEvent;

// One block's MIDI: the phrase events in [pos, end), as raw bytes at block-relative offsets. Fixed storage.
struct BlockMidi {
  MidiEvent ev[ClapTestHost::kMaxEvents];
  uint32_t n = 0;
  void fill(const std::vector<NoteEvent>& events, size_t& next, size_t pos, size_t end) {
    n = 0;
    while (next < events.size() && events[next].at < end) {
      const NoteEvent& e = events[next++];
      if (e.at < pos || n >= ClapTestHost::kMaxEvents) continue;
      ev[n++] = {(uint32_t) (e.at - pos), {(uint8_t) e.msg.getRawStatus(), (uint8_t) e.msg.getRawData1(), (uint8_t) e.msg.getRawData2()}};
    }
  }
};

// The instrument played the way a host plays it: blend set at sample 0, the phrase as CLAP MIDI events.
Stereo renderClap(double rate, size_t block, const std::vector<NoteEvent>& events, size_t total, double blend) {
  Stereo out;
  out.l.assign(total, 0.0f);
  out.r.assign(total, 0.0f);
  ClapTestHost host;
  if (!host.open() || !host.activate(rate, 1, (uint32_t) block) || !host.startProcessing()) {
    std::printf("FAIL cannot open the instrument at %.0f Hz block %zu\n", rate, block);
    std::exit(2);
  }
  check(host.inputPorts() == 0, "the instrument has no audio input port");
  std::vector<float> bl(block), br(block);
  float* chans[2] = {bl.data(), br.data()};
  auto bm = std::make_unique<BlockMidi>();
  const ParamEvent setBlend{0, (uint32_t) paramIndex("blend"), blend};
  size_t next = 0;
  for (size_t pos = 0; pos < total; pos += block) {
    const size_t end = std::min(pos + block, total);
    bm->fill(events, next, pos, end);
    if (!host.process(nullptr, chans, 2, (uint32_t) (end - pos), pos == 0 ? &setBlend : nullptr, pos == 0 ? 1u : 0u, bm->ev, bm->n)) {
      std::printf("FAIL process at %.0f Hz block %zu\n", rate, block);
      std::exit(2);
    }
    std::copy(bl.begin(), bl.begin() + (long) (end - pos), out.l.begin() + (long) pos);
    std::copy(br.begin(), br.begin() + (long) (end - pos), out.r.begin() + (long) pos);
  }
  host.stopProcessing();
  host.close();
  return out;
}
#endif

#if defined(GSDF_TEST_DSP_ONLY) || defined(INSTRUMENT_TEST_RT)
// ---- The plugin's GsdfDsp driven directly, the way the wrapper calls it ------------------------------------------
struct Direct {
  GsdfDsp dsp;
  std::vector<float> p;  // plain values, one per control, from the parameter table's own defaults
  explicit Direct(double rate, size_t maxBlock) {
    for (size_t i = 0; i < (size_t) GSDF_NUM_PARAMS; ++i) p.push_back(kParamTable[i].defaultValue);
    gsdf::ProcessSpec spec;
    spec.sampleRate = rate;
    spec.maximumBlockSize = (uint32_t) maxBlock;
    spec.numChannels = 2;
    dsp.prepare(spec);
  }
  void set(const char* id, double v) { p[paramIndex(id)] = (float) v; }
  // The context form, which is what every wrapper calls for a plugin with notes.
  void block(gsdf::AudioBlock<float>& blk, const gsdf::MidiBuffer& notes) {
    gsdf::AudioBlock<float> noSidechain;
    gsdf::MidiBuffer midiOut, in = notes;  // the context holds a non-const buffer: a copy, not a cast
    gsdf::ProcessContext ctx{blk, nullptr, 0, noSidechain, in, midiOut};
    dsp.process(ctx, p.data());
  }
  Stereo render(size_t n, size_t blockSize, const std::vector<NoteEvent>& ev) {
    return renderEvents(n, blockSize, ev, [&](gsdf::AudioBlock<float>& b, const gsdf::MidiBuffer& m) { block(b, m); });
  }
};
#endif

// ---- Measures ------------------------------------------------------------------------------------------------------
bool allFinite(const Stereo& s) {
  for (const auto* x : {&s.l, &s.r})
    for (float v : *x)
      if (!std::isfinite(v)) return false;
  return true;
}
double stepOf(const Stereo& s, size_t a, size_t b) { return std::max(maxStep(s.l, a, b), maxStep(s.r, a, b)); }
double peakOf2(const Stereo& s) { return std::max(peakOf(s.l), peakOf(s.r)); }

// One pitch against its expected value; tolerance = the estimator's worst case + the float term (as
// tests/golden/golden.cpp).
bool pitchOk(const std::vector<float>& x, size_t from, size_t to, double rate, double want, double relFloat, std::string* say) {
  const FreqEstimate e = measureFrequency(x, from, to, rate);
  const double tol = want * (e.relBound + relFloat);
  *say = "measured " + std::to_string(e.hz) + " Hz, want " + std::to_string(want) + " +-" + std::to_string(tol) + " over " +
         std::to_string(e.cycles) + " cycles";
  return e.ok && e.cycles >= 100 && std::fabs(e.hz - want) <= tol;
}

#if !defined(GSDF_TEST_DSP_ONLY) && !defined(INSTRUMENT_TEST_RT)
// ---- instrument_render -------------------------------------------------------------------------------------------
// The checks on one render of the phrase. Each returns an empty string when it holds, or what is wrong.

// (a) The mean of the held chord is within what a partial cycle of each note can leave. For a zero-mean periodic
// signal of period P and peak pk, the area from any start to any end is at most pk * P / 2 (it is 0 over a whole
// period, and grows by at most pk per sample in from either end), so the mean over a window of T seconds is at
// most pk * P / (2 T); a sine's own bound 2 A / (2 pi f T) (tests/matrix/render_matrix.cpp) is the same order and
// is below it. The chord's three notes add, each with the window's peak as its pk.
std::string checkDc(const Stereo& s, double rate, size_t a, size_t b, double eps) {
  double bound = 0;
  const double T = (double) (b - a) / rate;
  for (int note : {60, 64, 67}) bound += peakOf2(s) * (1.0 / (440.0 * std::pow(2.0, (note - 69) / 12.0))) / (2.0 * T);
  bound *= 1.0 + eps;
  for (const auto* x : {&s.l, &s.r}) {
    double sum = 0;
    for (size_t i = a; i < b; ++i) sum += (*x)[i];
    const double mean = std::fabs(sum / (double) (b - a));
    if (mean > bound) return "the held chord's mean " + std::to_string(mean) + " is above the partial-cycle bound " + std::to_string(bound);
  }
  return "";
}

// (b) From the last note-off + the release time + one block to the end, the output is exactly 0.0.
std::string checkTail(const Stereo& s, double rate, size_t block, size_t offAt, double releaseSeconds) {
  const size_t from = offAt + releaseSamples(releaseSeconds, rate, block);
  if (from >= s.l.size()) return "the render ends before the release does";
  for (size_t i = from; i < s.l.size(); ++i)
    if (s.l[i] != 0.0f || s.r[i] != 0.0f) return "sample " + std::to_string(i) + " is not 0.0 (" + std::to_string(s.l[i]) + "), from " + std::to_string(from);
  return "";
}

// (c) No click at a note-on or note-off. A step in the sum of eight voices can be as large as a voice's own
// saw reset when two of them coincide, so the largest step near an event cannot be compared with the largest
// step elsewhere: the plan's held-chord reference failed that way, by 15 % (the run stacks eight voices, the
// chord three), and the largest step of every steady stretch failed by 3 % at the one reset in the whole
// render that happened to fall in a window. What an event adds to the sound is exactly the difference between
// the render and the same render WITHOUT that event, so the check looks at that: within the steal fade + 1 ms
// of the event (VoiceManager::setSampleRate's 2 ms, plus 1 ms) the largest step of the difference is no larger
// than the largest step of the render's steady stretches (every sample outside every event's window), times
// (1 + float_rel_eps). A voice that fades in, out or away has the steps of one voice, below the sum's; a voice
// cut at its peak steps by its whole level, which is not.
struct Without {
  size_t lo, hi;  // the window: [lo, hi) of the render
  Stereo slice;   // the render without this event, over the window
};
size_t clickWindow(double rate) { return (size_t) std::ceil((0.002 + 0.001) * rate); }

// The render without each note event in turn, kept over that event's window only.
std::vector<Without> renderWithout(double rate, const std::vector<NoteEvent>& ev, size_t total, double blend) {
  const size_t w = clickWindow(rate);
  std::vector<Without> all;
  for (size_t k = 0; k < ev.size(); ++k) {
    if (!ev[k].msg.isNoteOn() && !ev[k].msg.isNoteOff()) continue;
    std::vector<NoteEvent> rest = ev;
    rest.erase(rest.begin() + (long) k);
    const Stereo r = renderClap(rate, 8192, rest, total, blend);  // the block size does not change a sample ((d))
    Without x;
    x.lo = ev[k].at > w + 1 ? ev[k].at - w - 1 : 0;
    x.hi = std::min(ev[k].at + w, total);
    x.slice.l.assign(r.l.begin() + (long) x.lo, r.l.begin() + (long) x.hi);
    x.slice.r.assign(r.r.begin() + (long) x.lo, r.r.begin() + (long) x.hi);
    all.push_back(std::move(x));
  }
  return all;
}

std::string checkClicks(const Stereo& s, const std::vector<NoteEvent>& ev, const std::vector<Without>& without, double rate, double eps,
                        double* windowOut = nullptr, double* steadyOut = nullptr) {
  const size_t w = clickWindow(rate);
  std::vector<char> near(s.l.size(), 0);
  for (const NoteEvent& e : ev) {
    if (!e.msg.isNoteOn() && !e.msg.isNoteOff()) continue;
    for (size_t i = e.at > w + 1 ? e.at - w - 1 : 0; i < std::min(e.at + w, near.size()); ++i) near[i] = 1;
  }
  double steady = 0;
  for (size_t i = 1; i < s.l.size(); ++i)
    if (!near[i]) steady = std::max({steady, (double) std::fabs(s.l[i] - s.l[i - 1]), (double) std::fabs(s.r[i] - s.r[i - 1])});
  double worst = 0;
  size_t worstAt = 0;
  for (const Without& x : without) {
    for (size_t i = x.lo + 1; i < x.hi; ++i) {
      const size_t j = i - x.lo;
      const double dl = (double) (s.l[i] - x.slice.l[j]) - (double) (s.l[i - 1] - x.slice.l[j - 1]);
      const double dr = (double) (s.r[i] - x.slice.r[j]) - (double) (s.r[i - 1] - x.slice.r[j - 1]);
      const double d = std::max(std::fabs(dl), std::fabs(dr));
      if (d > worst) { worst = d; worstAt = i; }
    }
  }
  if (windowOut) *windowOut = worst;
  if (steadyOut) *steadyOut = steady;
  if (!(steady > 0.0)) return "the steady sections are silent";
  if (worst > steady * (1.0 + eps))
    return "step " + std::to_string(worst) + " of an event's own sound near sample " + std::to_string(worstAt) + " > steady step " + std::to_string(steady);
  return "";
}

// (d) The same notes: a render equals the reference within float_rel_eps x peak.
std::string checkSame(const Stereo& s, const Stereo& ref, double eps, double* worstOut = nullptr) {
  const double peak = peakOf2(ref);
  double worst = 0;
  for (size_t i = 0; i < ref.l.size(); ++i)
    worst = std::max({worst, (double) std::fabs(s.l[i] - ref.l[i]), (double) std::fabs(s.r[i] - ref.r[i])});
  if (worstOut) *worstOut = worst;
  if (!(peak > 0.0)) return "the reference is silent";
  if (worst > eps * peak) return "differs by " + std::to_string(worst) + " > " + std::to_string(eps * peak);
  return "";
}

// (e) The pedal holds: the note released while the pedal is down still sounds just before the pedal comes up, at
// no less than half its level just before the note-off (a release over that stretch would have taken it well
// under: -60 dB in the release time, 0.3 s).
std::string checkPedal(const Stereo& s, const std::vector<NoteEvent>& ev, double rate) {
  size_t down = 0, up = 0, offAt = 0;
  for (const NoteEvent& e : ev)
    if (e.msg.isController() && e.msg.getControllerNumber() == 64) {
      if (e.msg.getControllerValue() >= 64 && down == 0) down = e.at;
      else if (e.msg.getControllerValue() < 64 && down != 0 && up == 0) up = e.at;
    }
  for (const NoteEvent& e : ev)
    if (e.msg.isNoteOff() && e.at > down && offAt == 0) offAt = e.at;
  if (!down || !up || !offAt) return "the phrase has no pedal section";
  const size_t win = atSeconds(0.05, rate);
  auto rms = [&](size_t end) {
    double sq = 0;
    for (size_t i = end - win; i < end; ++i) sq += (double) s.l[i] * s.l[i];
    return std::sqrt(sq / (double) win);
  };
  const double before = rms(offAt), held = rms(up);
  if (!(before > 0.0)) return "the pedal note is silent before its note-off";
  if (held < 0.5 * before) return "the note died under the pedal: level " + std::to_string(held) + " vs " + std::to_string(before);
  return "";
}

void renderMode(const gsdf::JsonValue& th, const std::string& phrasePath) {
  const double eps = gsdftest::threshold(th, "float_rel_eps");
  const double release = patchDefault("release");
  const auto rates = gsdftest::thresholdList(th, "rates_hz"), blocks = gsdftest::thresholdList(th, "block_sizes");
  const double blends[2] = {0.0, 100.0};
  int renders = 0;
  for (double rate : rates) {
    const std::vector<NoteEvent> ev = loadPhrase(phrasePath, rate);
    const size_t total = atSeconds(7.5, rate), offAt = lastNoteOff(ev);
    check(ev.size() > 300 && std::abs((long) offAt - (long) atSeconds(6.0, rate)) <= 1, tag(rate, 0, "the phrase's last note-off is at 6.0 s"));
    // Re-struck key: a note-off of 60 and then a note-on of 60 at one sample, in that order.
    {
      bool restruck = false;
      for (size_t i = 0; i + 1 < ev.size(); ++i)
        restruck |= ev[i].msg.isNoteOff() && ev[i + 1].msg.isNoteOn() && ev[i].at == ev[i + 1].at && ev[i].msg.getNoteNumber() == ev[i + 1].msg.getNoteNumber();
      check(restruck, tag(rate, 0, "the phrase holds a note-off then a note-on of one key at one sample"));
    }
    // The steady chord: after attack + decay of the synth (0.01 s + 0.15 s) have run, and before its note-off.
    const size_t steadyA = atSeconds(0.5, rate), steadyB = atSeconds(1.4, rate);
    for (double blend : blends) {
      const std::vector<Without> without = renderWithout(rate, ev, total, blend);
      std::vector<Stereo> out;
      for (double bd : blocks) {
        const size_t block = (size_t) bd;
        out.push_back(renderClap(rate, block, ev, total, blend));
        ++renders;
        const Stereo& s = out.back();
        const std::string t = tag(rate, block, "blend " + std::to_string((int) blend) + "%");
        check(allFinite(s), "no NaN/Inf, " + t);
        check(peakOf2(s) > 0.0, "the phrase sounds, " + t);
        std::string r = checkDc(s, rate, steadyA, steadyB, eps);
        check(r.empty(), "(a) " + r + ", " + t);
        r = checkTail(s, rate, block, offAt, release);
        check(r.empty(), "(b) no stuck note: " + r + ", " + t);
        double win = 0, steady = 0;
        r = checkClicks(s, ev, without, rate, eps, &win, &steady);
        check(r.empty(), "(c) no click: " + r + ", " + t);
        if (block == 8192 && rate == 48000.0) std::printf("  blend %3d%%: largest step of an event's own sound %.5f, steady sections %.5f\n", (int) blend, win, steady);
        r = checkPedal(s, ev, rate);
        check(r.empty(), "(e) " + r + ", " + t);
      }
      // (d) the renders at blocks 1 and 37 equal the 8192 render (the last of `blocks`).
      const Stereo& ref = out.back();
      for (size_t k = 0; k + 1 < out.size(); ++k) {
        double worst = 0;
        const std::string r = checkSame(out[k], ref, eps, &worst);
        check(r.empty(), "(d) same notes: " + r + ", " + tag(rate, (size_t) blocks[k], "blend " + std::to_string((int) blend) + "%, vs block 8192"));
        if (rate == 48000.0) std::printf("  blend %3d%%: block %5zu vs 8192: worst difference %.3g (limit %.3g)\n", (int) blend, (size_t) blocks[k], worst, eps * peakOf2(ref));
      }

      // Rule 8: each check must fail on a deliberate break. At 48 kHz only, the render the breaks are made from
      // is the block-8192 one for (b) and (c), block 37 for (d).
      if (rate == 48000.0) {
        const std::string t = "blend " + std::to_string((int) blend) + "%";
        // (b): the phrase without its last note-off leaves a note held to the end.
        {
          std::vector<NoteEvent> cut = ev;
          for (size_t i = cut.size(); i-- > 0;)
            if (cut[i].msg.isNoteOff() && cut[i].at == offAt) { cut.erase(cut.begin() + (long) i); break; }
          const Stereo s = renderClap(rate, 8192, cut, total, blend);
          const std::string r = checkTail(s, rate, 8192, offAt, release);
          std::printf("  rule 8, a note-off removed (%s): (b) says: %s\n", t.c_str(), r.empty() ? "NOTHING" : r.c_str());
          check(!r.empty(), "(b) can fail: with the last note-off removed the tail must not be silent, " + t);
        }
        // (d): one note-on one sample late in the block-37 run only.
        {
          std::vector<NoteEvent> late = ev;
          for (NoteEvent& e : late)
            if (e.msg.isNoteOn() && e.msg.getNoteNumber() == 72) { e.at += 1; break; }
          const Stereo s = renderClap(rate, 37, late, total, blend);
          double worst = 0;
          const std::string r = checkSame(s, ref, eps, &worst);
          std::printf("  rule 8, a note-on one sample late at block 37 (%s): (d) says: %s\n", t.c_str(), r.empty() ? "NOTHING" : r.c_str());
          check(!r.empty(), "(d) can fail: a note-on one sample late must differ from the block-8192 render, " + t);
        }
        // (c): a step planted at a note-on. The step is three times the largest steady step.
        {
          Stereo s = ref;
          double steady = 0;
          checkClicks(s, ev, without, rate, eps, nullptr, &steady);
          size_t at = 0;
          for (const NoteEvent& e : ev)
            if (e.msg.isNoteOn() && e.at > atSeconds(2.0, rate)) { at = e.at; break; }
          for (size_t i = at; i < s.l.size(); ++i) s.l[i] += (float) (3.0 * steady);
          const std::string r = checkClicks(s, ev, without, rate, eps);
          std::printf("  rule 8, a step planted at sample %zu (%s): (c) says: %s\n", at, t.c_str(), r.empty() ? "NOTHING" : r.c_str());
          check(!r.empty(), "(c) can fail: a planted step at a note-on must be caught, " + t);
        }
      }
    }
  }
  std::printf("instrument_render: %d renders (%zu rates x %zu blocks x 2 blends)\n", renders, rates.size(), blocks.size());
}

// listen: the phrase at 44.1/48/96 kHz, blend 0 and 100 %, as stereo WAVs for a person to hear. 512 frames is
// a common host block.
int listenMode(const gsdf::JsonValue& th, const std::string& phrasePath, const fs::path& dir) {
  fs::create_directories(dir);
  for (double rate : gsdftest::thresholdList(th, "rates_hz"))
    for (int blend : {0, 100}) {
      const std::vector<NoteEvent> ev = loadPhrase(phrasePath, rate);
      const Stereo s = renderClap(rate, 512, ev, atSeconds(7.5, rate), blend);
      std::vector<float> inter(s.l.size() * 2);
      for (size_t i = 0; i < s.l.size(); ++i) { inter[2 * i] = s.l[i]; inter[2 * i + 1] = s.r[i]; }
      const std::string path = (dir / ("instrument_" + std::to_string((int) rate) + "_" + std::to_string(blend) + ".wav")).string();
      if (!gsdf::writeWav(path.c_str(), inter.data(), s.l.size(), 2, (uint32_t) rate)) {
        std::printf("FAIL cannot write %s\n", path.c_str());
        return 1;
      }
      std::printf("wrote %s (peak %.3f)\n", path.c_str(), peakOf2(s));
    }
  return 0;
}
#endif  // render, listen

#if defined(GSDF_TEST_DSP_ONLY)
// ---- instrument_bend_wheel ---------------------------------------------------------------------------------------
// Pitch bend and mod wheel act at their own sample, at every rate x block; velocity is linear.
void bendWheelMode(const gsdf::JsonValue& th) {
  const double eps = gsdftest::threshold(th, "float_rel_eps"), tolDb = gsdftest::threshold(th, "level_tol_db");
  const fs::path dir = gsdf::testing::makeScratchDir("gsdftest_instrument_bend_");
  fs::create_directories(dir);
  const std::string sine = writeSine(dir, "sine441.wav", 441.0, 2.0);
  const size_t P = 12345;  // the bend / wheel sample: odd, not a multiple of 37 or 8192
  int runs = 0;
  for (double rate : gsdftest::thresholdList(th, "rates_hz"))
    for (double bd : gsdftest::thresholdList(th, "block_sizes")) {
      const size_t block = (size_t) bd;
      // The notes start after two ramp lengths (gain/v2's 10 ms), so the blend change at the first block is over.
      const size_t lead = atSeconds(2.0 * gsdftest::threshold(th, "ramp_ms") / 1000.0, rate);
      const size_t period = (size_t) std::ceil(rate / 441.0) + 1;
      const size_t n = P + atSeconds(0.5, rate);
      const auto on = gsdf::MidiMessage::noteOn(0, 60, 100);
      ++runs;

      // The sampler (blend 100 %) plays a loaded 441 Hz sine; the bend to 16383 lands at sample P.
      auto sampler = [&](const std::vector<NoteEvent>& ev) {
        Direct d(rate, block);
        d.set("blend", 100.0);
        d.dsp.loadFile("keys", sine.c_str());
        return d.render(n, block, ev);
      };
      const Stereo plain = sampler({{lead, on}});
      const Stereo bent = sampler({{lead, on}, {P, gsdf::MidiMessage::pitchBend(0, 16383)}});
      bool same = true;
      for (size_t i = 0; i < P; ++i) same &= plain.l[i] == bent.l[i] && plain.r[i] == bent.r[i];
      check(same, "sampler: the output before the bend is bit-identical to the unbent render, " + tag(rate, block));
      bool differs = false;
      for (size_t i = P; i < P + period; ++i) differs |= plain.l[i] != bent.l[i];
      check(differs, "sampler: the bend acts within one period of its sample, " + tag(rate, block));
      std::string say;
      const bool unbentOk = pitchOk(plain.l, P + period, n, rate, 441.0, eps, &say);
      check(unbentOk, "sampler: unbent note 60 plays the file's pitch: " + say + ", " + tag(rate, block));
      const bool bendOk = pitchOk(bent.l, P + period, n, rate, 441.0 * std::pow(2.0, 2.0 / 12.0), eps, &say);
      check(bendOk, "sampler: bent to 16383 plays +2 semitones after one period: " + say + ", " + tag(rate, block));
      if (block == 8192 && rate == 48000.0) std::printf("  sampler bend: %s\n", say.c_str());

      // The synth (blend 0 %): the mod wheel at P changes the sound there and not before.
      auto synth = [&](const std::vector<NoteEvent>& ev) {
        Direct d(rate, block);
        d.set("blend", 0.0);
        return d.render(n, block, ev);
      };
      const Stereo calm = synth({{lead, on}});
      const Stereo vibrato = synth({{lead, on}, {P, gsdf::MidiMessage::controlChange(0, 1, 127)}});
      same = true;
      for (size_t i = 0; i < P; ++i) same &= calm.l[i] == vibrato.l[i] && calm.r[i] == vibrato.r[i];
      check(same, "synth: the output before the mod wheel is bit-identical, " + tag(rate, block));
      differs = false;
      for (size_t i = P; i < P + period; ++i) differs |= calm.l[i] != vibrato.l[i];
      check(differs, "synth: the mod wheel acts within one period of its sample, " + tag(rate, block));
      check(peakOf2(calm) > 0.0, "synth sounds, " + tag(rate, block));

      // Velocity is linear: vel 1 against vel 127 on the same note is 20 log10(127 / 1) dB.
      auto level = [&](int vel) {
        Direct d(rate, block);
        d.set("blend", 100.0);
        d.dsp.loadFile("keys", sine.c_str());
        const Stereo s = d.render(lead + atSeconds(0.6, rate), block, {{lead, gsdf::MidiMessage::noteOn(0, 60, vel)}});
        const size_t a = lead + atSeconds(0.3, rate), b = a + atSeconds(0.25, rate);  // window >= 0.25 s, settled
        double sq = 0;
        for (size_t i = a; i < b; ++i) sq += (double) s.l[i] * s.l[i];
        return std::sqrt(sq / (double) (b - a));
      };
      const double lo = level(1), hi = level(127);
      const double db = 20.0 * std::log10(hi / lo), want = 20.0 * std::log10(127.0 / 1.0);
      check(lo > 0.0 && std::fabs(db - want) <= tolDb, "velocity 127 over 1 is " + std::to_string(db) + " dB, want " + std::to_string(want) + " +-" + std::to_string(tolDb) + ", " + tag(rate, block));
    }
  std::error_code ec;
  fs::remove_all(dir, ec);
  std::printf("instrument_bend_wheel: %d rate x block runs\n", runs);
}

// ---- instrument_file ----------------------------------------------------------------------------------------------
// A sample file handed to the plugin's file hook: read off the audio thread, plays across the keyboard, comes
// back with the session; a refused or empty one changes nothing.
void fileMode(const gsdf::JsonValue& th) {
  const double eps = gsdftest::threshold(th, "float_rel_eps");
  const fs::path dir = gsdf::testing::makeScratchDir("gsdftest_instrument_file_");
  fs::create_directories(dir);
  const std::string sine = writeSine(dir, "sine441.wav", 441.0, 4.0);
  const int notes[3] = {48, 60, 72};
  int runs = 0;
  for (double rate : gsdftest::thresholdList(th, "rates_hz"))
    for (double bd : gsdftest::thresholdList(th, "block_sizes")) {
      const size_t block = (size_t) bd;
      const std::string t = tag(rate, block);
      ++runs;
      // A note held for 0.6 s then all sound off: >= 100 cycles even of the lowest key (220.5 Hz).
      const size_t phraseLen = atSeconds(0.6, rate), skip = atSeconds(0.05, rate);

      // 1. The file arrives on the main thread while an audio thread runs the plugin with notes.
      {
        Direct d(rate, block);
        d.set("blend", 100.0);
        check(!d.dsp.consumeStateDirty(), "nothing is dirty before a file is loaded, " + t);
        constexpr uint64_t kRing = 8;  // phrases the audio thread may be ahead of the reader
        std::vector<std::vector<float>> slot(kRing, std::vector<float>(phraseLen));
        std::atomic<bool> stop{false};
        std::atomic<uint64_t> phrases{0}, consumed{0};
        std::thread audio([&] {
          std::vector<NoteEvent> ev = {{0, gsdf::MidiMessage::noteOn(0, 60, 100)}, {phraseLen - 1, gsdf::MidiMessage::controlChange(0, 120, 0)}};
          while (!stop.load()) {
            const uint64_t k = phrases.load();
            if (k >= consumed.load() + kRing) { std::this_thread::sleep_for(std::chrono::milliseconds(1)); continue; }
            ev[0].msg = gsdf::MidiMessage::noteOn(0, notes[k % 3], 100);
            Stereo s = d.render(phraseLen, block, ev);
            slot[k % kRing] = s.l;
            phrases.store(k + 1);
          }
        });
        while (phrases.load() < 2) std::this_thread::yield();  // the audio thread is running, on the built-in tone
        d.dsp.loadFile("keys", sine.c_str());
        const uint64_t base = phrases.load();  // read after the load returns: the phrase after this one is wholly the file
        consumed.store(base);
        check(d.dsp.consumeStateDirty(), "a loaded file marks the state changed, " + t);
        check(!d.dsp.consumeStateDirty(), "...once, " + t);
        while (phrases.load() < base + 4) std::this_thread::yield();
        for (uint64_t j = 1; j <= 3; ++j) {
          const uint64_t k = base + j;
          std::string say;
          const int note = notes[k % 3];
          check(pitchOk(slot[k % kRing], skip, phraseLen, rate, 441.0 * std::pow(2.0, (note - 60) / 12.0), eps, &say),
                "note " + std::to_string(note) + " plays the loaded file across the keyboard: " + say + ", " + t);
          if (block == 8192 && rate == 48000.0) std::printf("  file, note %d: %s\n", note, say.c_str());
        }
        stop.store(true);
        consumed.store(UINT64_MAX / 2);
        audio.join();
      }

      // 2-4. Refusals, the saved session and a missing file.
      auto note = [&](Direct& d, int n) {
        return d.render(phraseLen, block, {{0, gsdf::MidiMessage::noteOn(0, n, 100)}});
      };
      Direct d(rate, block);
      d.set("blend", 100.0);
      const Stereo builtIn = note(d, 69);  // built-in tone, note 69
      check(peakOf2(builtIn) > 0.0, "the built-in tone sounds, " + t);
      d.dsp.reset();
      d.dsp.loadFile("keys", sine.c_str());
      d.dsp.consumeStateDirty();
      gsdf::StateBag before;
      d.dsp.saveState(before);
      // "gsdfcore.file.keys" is a frozen saved identity key: what the first release wrote for the sample file.
      check(before.getString("gsdfcore.file.keys") == sine, "the session holds the file's path, " + t);
      d.dsp.loadFile("nope", sine.c_str());
      check(!d.dsp.consumeStateDirty(), "a file for a stage that does not exist changes nothing, " + t);
      d.dsp.loadFile("synth", sine.c_str());
      check(!d.dsp.consumeStateDirty(), "a file for a stage that loads no file changes nothing, " + t);
      d.dsp.loadFile("keys", "");
      check(!d.dsp.consumeStateDirty(), "an empty path (cancel) changes nothing, " + t);
      d.dsp.loadFile("keys", (dir / "missing.wav").string().c_str());
      check(!d.dsp.consumeStateDirty(), "a file that cannot be read changes nothing, " + t);
      gsdf::StateBag after;
      d.dsp.saveState(after);
      check(after.getString("gsdfcore.file.keys") == sine && !after.has("gsdfcore.file.nope") && !after.has("gsdfcore.file.synth"),
            "the session still holds the one good file, " + t);
      d.dsp.reset();
      const Stereo stillFile = d.render(phraseLen, block, {{0, gsdf::MidiMessage::noteOn(0, 60, 100)}});
      std::string say;
      check(pitchOk(stillFile.l, skip, phraseLen, rate, 441.0, eps, &say), "after the refusals the file still plays: " + say + ", " + t);

      // A fresh instance takes the session before prepare (the order a host uses) and plays the same file.
      {
        GsdfDsp fresh;
        fresh.loadState(before);
        gsdf::ProcessSpec spec;
        spec.sampleRate = rate;
        spec.maximumBlockSize = (uint32_t) block;
        spec.numChannels = 2;
        fresh.prepare(spec);
        Direct view(rate, block);  // only for its param array
        view.set("blend", 100.0);
        const Stereo s = renderEvents(phraseLen, block, {{0, gsdf::MidiMessage::noteOn(0, 60, 100)}},
                                      [&](gsdf::AudioBlock<float>& b, const gsdf::MidiBuffer& m) {
                                        gsdf::AudioBlock<float> noSidechain;
                                        gsdf::MidiBuffer out, in = m;  // a copy, not a cast
                                        gsdf::ProcessContext ctx{b, nullptr, 0, noSidechain, in, out};
                                        fresh.process(ctx, view.p.data());
                                      });
        check(pitchOk(s.l, skip, phraseLen, rate, 441.0, eps, &say), "a session's file plays again in a new instance: " + say + ", " + t);
        check(fresh.consumeStateDirty() == false, "loading a session is not a change to save, " + t);
      }
      // A session naming a file that is gone plays the built-in tone, exactly as an instance with no file.
      {
        gsdf::StateBag gone = before;
        // frozen saved identity key
        gone.setString("gsdfcore.file.keys", (dir / "gone.wav").string());
        Direct lost(rate, block);
        lost.set("blend", 100.0);
        lost.dsp.loadState(gone);
        const Stereo s = note(lost, 69);
        bool identical = s.l.size() == builtIn.l.size();
        for (size_t i = 0; identical && i < s.l.size(); ++i) identical = s.l[i] == builtIn.l[i] && s.r[i] == builtIn.r[i];
        check(identical, "a session naming a missing file plays the built-in tone, " + t);
      }
    }
  std::error_code ec;
  fs::remove_all(dir, ec);
  std::printf("instrument_file: %d rate x block runs\n", runs);
}
#endif  // DSP only

#if defined(INSTRUMENT_TEST_RT)
// ---- instrument_rt -------------------------------------------------------------------------------------------------
// (1) The CLAP instrument plays the phrase under the audio-thread guard at every rate x block, with the blend
// changing every block, while a second thread loads files into another instance 50 times. (2) The plugin's DSP
// plays notes on an audio thread while the main thread loads files into the SAME instance 50 times. In both the
// guard counts every allocation, free, lock and file call on the audio thread: all must be 0. `planted` frees an
// object on the audio thread of (2): the guard must report it.
gsdf_rt_counts snapshot() {
  gsdf_rt_counts c;
  gsdf_rtguard_counts(&c);
  return c;
}

int rtMode(const gsdf::JsonValue& th, const std::string& phrasePath, bool planted) {
  const fs::path dir = gsdf::testing::makeScratchDir(planted ? "gsdftest_instrument_rt_p_" : "gsdftest_instrument_rt_");
  fs::create_directories(dir);
  const std::string files[2] = {writeSine(dir, "a.wav", 441.0, 1.0), writeSine(dir, "b.wav", 220.5, 1.0)};
  constexpr int kLoads = 50;  // the plan's 50 loads per run
  const gsdf_rt_counts start = snapshot();
  int runs = 0;
  for (double rate : gsdftest::thresholdList(th, "rates_hz"))
    for (double bd : gsdftest::thresholdList(th, "block_sizes")) {
      const size_t block = (size_t) bd;
      const std::vector<NoteEvent> ev = loadPhrase(phrasePath, rate);
      const size_t total = atSeconds(7.5, rate);

      // (1) the CLAP instrument, with a loader thread on a second instance
      std::atomic<bool> loaded{false};
      std::thread loader([&] {
        Direct other(rate, block);
        for (int i = 0; i < kLoads; ++i) other.dsp.loadFile("keys", files[i % 2].c_str());
        loaded.store(true);
      });
      ClapTestHost host;
      if (!host.open() || !host.activate(rate, 1, (uint32_t) block)) { std::printf("FAIL cannot open the instrument at %.0f Hz block %zu\n", rate, block); return 1; }
      std::vector<float> bl(block), br(block);
      float* chans[2] = {bl.data(), br.data()};
      auto bm = std::make_unique<BlockMidi>();
      gsdf_rtguard_arm();
      const bool started = host.startProcessing();
      gsdf_rtguard_disarm();
      if (!started) { std::printf("FAIL start_processing\n"); return 1; }
      const double blends[3] = {0.0, 100.0, 50.0};
      size_t next = 0, cycle = 0;
      for (size_t pos = 0; pos < total; pos += block, ++cycle) {
        const size_t end = std::min(pos + block, total);
        bm->fill(ev, next, pos, end);
        const ParamEvent setBlend{0, (uint32_t) paramIndex("blend"), blends[cycle % 3]};
        gsdf_rtguard_arm();
        const bool ok = host.process(nullptr, chans, 2, (uint32_t) (end - pos), &setBlend, 1, bm->ev, bm->n);
        gsdf_rtguard_disarm();
        if (!ok) { std::printf("FAIL process at %.0f Hz block %zu\n", rate, block); return 1; }
      }
      gsdf_rtguard_arm();
      host.reset();
      gsdf_rtguard_disarm();
      gsdf_rtguard_arm();
      host.stopProcessing();
      gsdf_rtguard_disarm();
      host.close();
      loader.join();

      // (2) the DSP on an audio thread, the main thread loading into it
      Direct d(rate, block);
      d.set("blend", 100.0);
      std::atomic<bool> stop{false};
      std::thread audio([&] {
        const size_t phraseLen = std::max(block, atSeconds(0.1, rate));
        const std::vector<NoteEvent> notes = {{0, gsdf::MidiMessage::noteOn(0, 60, 127)}, {phraseLen - 1, gsdf::MidiMessage::controlChange(0, 120, 0)}};
        std::vector<float> l(block), r(block);
        float* ch[2] = {l.data(), r.data()};
        gsdf::MidiBuffer on, off, none;
        on.addEvent(notes[0].msg, 0);
        off.addEvent(notes[1].msg, (int) ((phraseLen - 1) % block));
        while (!stop.load()) {
          // The planted break: an object made off the guard and freed on it, as a handover that freed the old
          // bank on the audio thread would.
          std::vector<float>* volatile junk = planted ? new std::vector<float>(16) : nullptr;
          for (size_t pos = 0; pos < phraseLen; pos += block) {
            std::fill(l.begin(), l.end(), 0.0f);
            std::fill(r.begin(), r.end(), 0.0f);
            gsdf::AudioBlock<float> blk(ch, 2, block);
            const bool last = pos + block >= phraseLen;
            gsdf_rtguard_arm();
            d.block(blk, pos == 0 ? on : (last ? off : none));
            if (planted && pos == 0) delete junk;
            gsdf_rtguard_disarm();
          }
          std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
      });
      for (int i = 0; i < kLoads; ++i) {
        d.dsp.loadFile("keys", files[i % 2].c_str());
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }
      stop.store(true);
      audio.join();
      check(loaded.load(), "the loader thread finished, " + tag(rate, block));
      ++runs;
    }
  const gsdf_rt_counts end = snapshot();
  const long mal = end.malloc_calls - start.malloc_calls, fr = end.free_calls - start.free_calls,
             lk = end.lock_calls - start.lock_calls, fl = end.file_calls - start.file_calls;
  std::printf("RTGUARD malloc=%ld free=%ld lock=%ld file=%ld  (%d rate x block runs, %d loads each side)\n", mal, fr, lk, fl, runs, kLoads);
  std::error_code ec;
  fs::remove_all(dir, ec);
  if (mal || fr || lk || fl) {
    std::printf("RTGUARD VIOLATION: malloc=%ld free=%ld lock=%ld file=%ld\n", mal, fr, lk, fl);
    void* pcs[24];
    const int k = gsdf_rtguard_first(pcs, 24);
    for (int i = 0; i < k; ++i) {
      Dl_info info{};
      if (dladdr(pcs[i], &info))
        std::printf("  #%d %p %s (%s)\n", i, pcs[i], info.dli_sname ? info.dli_sname : "?", info.dli_fname ? info.dli_fname : "?");
    }
    return 1;
  }
  if (gFails) return 1;
  std::printf("RTGUARD PASSED\n");
  return 0;
}
#endif
}  // namespace

int main(int argc, char** argv) {
  std::setvbuf(stdout, nullptr, _IONBF, 0);
  if (argc < 3) {
    std::fprintf(stderr, "usage: instrument_test <mode> <thresholds.json> [phrase.mid] [out dir | planted]\n");
    return 2;
  }
  const std::string mode = argv[1];
  const gsdf::JsonValue th = gsdftest::loadThresholds(argv[2]);
  const std::string phrase = argc > 3 ? argv[3] : "";
  (void) phrase;
#if !defined(GSDF_TEST_DSP_ONLY) && !defined(INSTRUMENT_TEST_RT)
  if (mode == "render") renderMode(th, phrase);
  else if (mode == "listen") return argc > 4 ? listenMode(th, phrase, argv[4]) : 2;
  else return 2;
#elif defined(GSDF_TEST_DSP_ONLY)
  if (mode == "bend_wheel") bendWheelMode(th);
  else if (mode == "file") fileMode(th);
  else return 2;
#else
  if (mode == "rt") {
    gsdf_rtguard_clear_first();
    return rtMode(th, phrase, argc > 4 && std::strcmp(argv[4], "planted") == 0);
  }
  return 2;
#endif
  if (gFails) {
    std::printf("%d check(s) failed\n", gFails);
    return 1;
  }
  std::printf("PASSED\n");
  return 0;
}
