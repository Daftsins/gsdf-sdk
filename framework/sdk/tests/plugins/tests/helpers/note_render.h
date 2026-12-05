// Test helpers for the SDK note players (gsdf::SawLadderSynth, gsdf::PolySampler), shared and header-only:
//  - renderNotes: a player over stereo buffers from a timeline of (sample, MidiMessage) at any block size;
//  - the frequency estimator and its worst-case bound;
//  - NoteTests<M, Voices, Release>: the checks every note player owes, written once (voice count, no stuck
//    notes, steal without a click, sample-exact events), and HardSteal, the planted no-fade voice manager the
//    steal check must fail on.
// A player M has a nested `Settings`, prepare(spec, Settings), set(Settings), process(block, notes), reset()
// and activeVoices(); NoteTests is told which two Settings fields are the voice count and the release.
#pragma once

#include <gsdf/dsp.h>
#include <gsdf/unit_test.h>

#include "tests/thresholds_read.h"
#include "tests/helpers/render_blocks.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace gsdftest {

struct NoteEvent {
  size_t at;  // sample index
  gsdf::MidiMessage msg;
};

struct Stereo {
  std::vector<float> l, r;
};

// Level -> note velocity. A voice scales linearly with vel/127 in both SDK examples
// (examples/synth/plugin.cpp and examples/sampler/plugin.cpp), so a level L dBFS is velocity
// round(127 * 10^(L/20)): -40 -> 1, -18 -> 16, 0 -> 127. At least 1, as 0 is a note-off.
inline int velocityFor(double levelDb) { return std::max(1, (int) std::lround(127.0 * std::pow(10.0, levelDb / 20.0))); }

inline size_t atSeconds(double seconds, double rate) { return (size_t) std::llround(seconds * rate); }

// Renders `n` samples in blocks of `block` through `process(AudioBlock&, const MidiBuffer&)`: each block gets
// the events of `events` (sorted by `at`) that fall inside it, rebased to the block's first sample, as the
// engine hands them over. The block is zeroed first, as a host hands an instrument its buffer.
template <class F>
Stereo renderEvents(size_t n, size_t block, const std::vector<NoteEvent>& events, F&& process) {
  Stereo out;
  out.l.assign(n, 0.0f);
  out.r.assign(n, 0.0f);
  gsdf::MidiBuffer mb;
  size_t ei = 0;
  for (size_t pos = 0; pos < n; pos += block) {
    const size_t end = std::min(pos + block, n);
    mb.clear();
    while (ei < events.size() && events[ei].at < end) {
      if (events[ei].at >= pos) mb.addEvent(events[ei].msg, (int) (events[ei].at - pos));
      ++ei;
    }
    float* ch[2] = {out.l.data() + pos, out.r.data() + pos};
    gsdf::AudioBlock<float> blk(ch, 2, end - pos);
    process(blk, mb);
  }
  return out;
}

// Renders `n` samples of player `m` from `events` (sorted by `at`), in blocks of `block`. `s` holds the
// player's Settings for the whole render. A player's own state carries on from the previous call.
template <class M>
Stereo renderNotes(M& m, size_t n, size_t block, const std::vector<NoteEvent>& events, const typename M::Settings& s) {
  return renderEvents(n, block, events, [&](gsdf::AudioBlock<float>& blk, const gsdf::MidiBuffer& mb) {
    m.set(s);
    m.process(blk, mb);
  });
}

// Prepares `m` at `rate`, starting at `s`.
template <class M>
void prepareModule(M& m, double rate, const typename M::Settings& s) {
  gsdf::ProcessSpec spec;
  spec.sampleRate = rate;
  spec.maximumBlockSize = 8192;
  spec.numChannels = 2;
  m.prepare(spec, s);
}

inline double peakOf(const std::vector<float>& x) {
  double pk = 0;
  for (float v : x) pk = std::max(pk, (double) std::fabs(v));
  return pk;
}

// Largest sample-to-sample step of channel `x` over samples [a, b).
inline double maxStep(const std::vector<float>& x, size_t a, size_t b) {
  double s = 0;
  for (size_t i = std::max<size_t>(a, 1); i < std::min(b, x.size()); ++i) s = std::max(s, (double) std::fabs(x[i] - x[i - 1]));
  return s;
}

// Time for a release to run out: ADSR's -80 dB idle threshold, reached from full level in 80/60 of the
// release time (the release is the time to fall 60 dB, gsdf::ADSR docs), plus one block and the 2 ms steal
// fade (VoiceManager::setSampleRate), and two samples of rounding.
inline size_t releaseSamples(double releaseSeconds, double rate, size_t block) {
  return (size_t) std::ceil(80.0 / 60.0 * releaseSeconds * rate) + block + (size_t) std::ceil(0.002 * rate) + 2;
}

// ---- Frequency: the mean period between linearly interpolated rising zero crossings -----------------------
struct FreqEstimate {
  double hz = 0;
  int cycles = 0;          // periods between the first and last crossing used
  double relBound = 0;     // worst-case relative error of the estimator alone
  bool ok = false;
};

// Estimator over x[from, to). Crossing i sits where x goes from < 0 to >= 0, placed by linear
// interpolation between the two samples. The mean period is (last - first) / (crossings - 1).
//
// Worst-case error of one crossing, derived: a sine of angular frequency w crossing zero between two
// samples a and b sample periods away (a + b = 1) is read at t* = -a + sin(wa) / (sin(wa) + sin(wb)); for
// small w this differs from the true zero by w^2 a b (b - a) / 6 (in sample periods^3 w^2). a b (b - a) is
// largest at a = (3 - sqrt 3) / 6, where it is 0.0962; 0.0962 / 6 = 1 / 62.4, rounded outward to 1 / 60. So
// a crossing is wrong by at most (2 pi f / rate)^2 / 60 samples, and the mean period (the difference of
// two crossings, over the cycle count) by 2 times that over (last - first).
inline FreqEstimate measureFrequency(const std::vector<float>& x, size_t from, size_t to, double rate) {
  FreqEstimate e;
  double first = 0, last = 0;
  int count = 0;
  to = std::min(to, x.size());
  for (size_t i = std::max<size_t>(from, 1); i < to; ++i) {
    if (x[i - 1] < 0.0f && x[i] >= 0.0f) {
      const double t = (double) (i - 1) + (double) (-x[i - 1]) / ((double) x[i] - (double) x[i - 1]);
      if (count == 0) first = t;
      last = t;
      ++count;
    }
  }
  if (count < 2) return e;
  e.cycles = count - 1;
  const double period = (last - first) / (double) e.cycles;
  e.hz = rate / period;
  const double w = 2.0 * M_PI * e.hz / rate;
  e.relBound = 2.0 * (w * w / 60.0) / (last - first);
  e.ok = true;
  return e;
}

// ---- A voice manager with no steal fade: the planted break the steal check must catch ---------------------
// A stolen voice is restarted on the spot, at full level, with no fade. V is a player's voice type.
template <class V, int N>
class HardSteal {
 public:
  V& voice(int i) { return v_[i]; }
  void noteOn(int note, float vel) {
    int slot = -1;
    for (int i = 0; i < N && slot < 0; ++i)
      if (!v_[i].isActive()) slot = i;
    if (slot < 0) {
      slot = 0;
      for (int i = 1; i < N; ++i)
        if (age_[i] < age_[slot]) slot = i;
    }
    note_[slot] = note;
    age_[slot] = ++clock_;
    v_[slot].noteOn(note, vel);
  }
  void noteOff(int note) {
    for (int i = 0; i < N; ++i)
      if (note_[i] == note && v_[i].isActive()) v_[i].noteOff();
  }
  // The same events as renderNotes, one sample at a time.
  Stereo render(size_t n, const std::vector<NoteEvent>& events, float gain) {
    Stereo out;
    out.l.assign(n, 0.0f);
    out.r.assign(n, 0.0f);
    size_t ei = 0;
    for (size_t i = 0; i < n; ++i) {
      while (ei < events.size() && events[ei].at <= i) {
        const gsdf::MidiMessage& m = events[ei].msg;
        if (m.isNoteOn()) noteOn(m.getNoteNumber(), m.getFloatVelocity());
        else if (m.isNoteOff()) noteOff(m.getNoteNumber());
        ++ei;
      }
      float sl = 0, sr = 0;
      for (int k = 0; k < N; ++k)
        if (v_[k].isActive()) {
          float l, r;
          v_[k].render(l, r);
          sl += l;
          sr += r;
        }
      out.l[i] = sl * gain;
      out.r[i] = sr * gain;
    }
    return out;
  }

 private:
  V v_[N];
  int note_[N] = {};
  unsigned long age_[N] = {};
  unsigned long clock_ = 0;
};

// ---- The checks every note player owes ---------------------------------------------------------------------
// M must have kMaxVoices, Settings, activeVoices() and reset(); `Voices` and `Release` are the Settings
// fields that hold the voice count and the release time (seconds).
template <class M, float M::Settings::*Voices, float M::Settings::*Release>
struct NoteTests : gsdf::UnitTest {
  using gsdf::UnitTest::UnitTest;
  std::unique_ptr<gsdf::JsonValue> th;
  // The ten keys of the steal check. 8 voices, 10 distinct notes: the stolen ones are neither lowest nor
  // highest. A player sets its own where a spread chord would make the steady chord's steps too large for
  // one cut voice to show above them.
  std::vector<int> stealNotes = {48, 52, 55, 60, 64, 67, 72, 76, 79, 84};

  // Tuned voices = V, then V + 2 notes held: exactly V sound (1, 4 and the ceiling).
  void checkVoiceCount(double rate, size_t block, int vel, const std::string& tag) {
    for (int V : {1, 4, (int) M::kMaxVoices}) {
      typename M::Settings p;
      p.*Voices = (float) V;
      auto m = std::make_unique<M>();
      prepareModule(*m, rate, p);
      std::vector<NoteEvent> ev;
      for (int i = 0; i < V + 2; ++i) ev.push_back({atSeconds(0.005 * i, rate), gsdf::MidiMessage::noteOn(0, 48 + 3 * i, vel)});
      renderNotes(*m, atSeconds(0.005 * (V + 2) + 0.1, rate), block, ev, p);
      expectEquals(m->activeVoices(), V, "patch voices = " + std::to_string(V) + ", " + std::to_string(V + 2) + " notes held " + tag);
      auto m2 = std::make_unique<M>();  // fewer notes than voices: no more voices than notes
      prepareModule(*m2, rate, p);
      std::vector<NoteEvent> ev2(ev.begin(), ev.begin() + 1);
      renderNotes(*m2, atSeconds(0.1, rate), block, ev2, p);
      expectEquals(m2->activeVoices(), 1, "one note, one voice " + tag);
    }
  }

  static size_t releaseSamples(double releaseSeconds, double rate, size_t block) {
    return gsdftest::releaseSamples(releaseSeconds, rate, block);
  }

  // After note-off, CC123, CC120 and reset(): exactly 0.0 and no voice active.
  void checkNoStuck(double rate, size_t block, int vel, const std::string& tag) {
    const typename M::Settings p;
    const double release = p.*Release;
    const size_t endAt = atSeconds(0.2, rate);
    for (int scenario = 0; scenario < 4; ++scenario) {
      const char* name[] = {"note-off", "all notes off CC123", "all sound off CC120", "reset()"};
      auto m = std::make_unique<M>();
      prepareModule(*m, rate, p);
      std::vector<NoteEvent> ev;
      for (int n : {60, 64, 67}) ev.push_back({atSeconds(0.01, rate), gsdf::MidiMessage::noteOn(0, n, vel)});
      size_t zeroFrom = 0, total = 0;
      Stereo out;
      if (scenario == 3) {
        const size_t n1 = atSeconds(0.1, rate);
        renderNotes(*m, n1, block, ev, p);
        expect(m->activeVoices() == 3, std::string("three notes sounding before reset ") + tag);
        m->reset();
        out = renderNotes(*m, atSeconds(0.05, rate), block, {}, p);
        zeroFrom = 0;
        total = out.l.size();
        expectEquals(m->activeVoices(), 0, std::string("no voice left after reset() ") + tag);
        auto again = renderNotes(*m, atSeconds(0.1, rate), block, {{0, gsdf::MidiMessage::noteOn(0, 60, vel)}}, p);
        expect(peakOf(again.l) > 0.0, "a note after reset() sounds " + tag);
      } else {
        if (scenario == 0)
          for (int n : {60, 64, 67}) ev.push_back({endAt, gsdf::MidiMessage::noteOff(0, n)});
        else if (scenario == 1) ev.push_back({endAt, gsdf::MidiMessage::controlChange(0, 123, 0)});
        else ev.push_back({endAt, gsdf::MidiMessage::controlChange(0, 120, 0)});
        const size_t run = scenario == 2 ? (size_t) std::ceil(0.002 * rate) + block + 2 : releaseSamples(release, rate, block);
        zeroFrom = endAt + run;
        total = zeroFrom + atSeconds(0.05, rate);
        out = renderNotes(*m, total, block, ev, p);
        expect(peakOf(out.l) > 0.0, std::string("the notes sounded before ") + name[scenario] + " " + tag);
      }
      bool exact0 = true;
      for (size_t i = zeroFrom; i < total; ++i) exact0 &= out.l[i] == 0.0f && out.r[i] == 0.0f;
      expect(exact0, std::string("exactly 0.0 after ") + name[scenario] + " " + tag);
      if (scenario != 3) expectEquals(m->activeVoices(), 0, std::string("no voice left after ") + name[scenario] + " " + tag);
    }
  }

  // Ten notes 20 ms apart on 8 voices, two stolen. Around each event the largest step is no larger than the
  // largest step of the steady chord of the same render (times 1 + float_rel_eps). `hard` renders the same
  // timeline through a voice manager with no fade; the same measure must reject it (rule 8).
  // `p` is set by the caller (fast envelope, 8 voices).
  void checkSteal(double rate, size_t block, int vel, const std::string& tag, const typename M::Settings& p,
                  const std::function<Stereo(size_t, const std::vector<NoteEvent>&)>& hard) {
    const double eps = gsdftest::threshold(*th, "float_rel_eps");
    const std::vector<int>& notes = stealNotes;
    const double first = 0.05, gap = 0.02;
    std::vector<NoteEvent> ev;
    for (int i = 0; i < 10; ++i) ev.push_back({atSeconds(first + gap * i, rate), gsdf::MidiMessage::noteOn(0, notes[i], vel)});
    const size_t total = atSeconds(first + gap * 9 + 0.3, rate);
    // steal fade: 2 ms (VoiceManager::setSampleRate), plus 1 ms
    const size_t w = (size_t) std::ceil((0.002 + 0.001) * rate);
    const size_t steadyA = atSeconds(first + gap * 9 + 0.2, rate), steadyB = total;
    auto measure = [&](const Stereo& s, double& window, double& steady) {
      steady = std::max(maxStep(s.l, steadyA, steadyB), maxStep(s.r, steadyA, steadyB));
      window = 0;
      for (size_t k = 8; k < 10; ++k) {  // events 9 and 10 steal
        const size_t a = ev[k].at > w ? ev[k].at - w : 0;
        window = std::max({window, maxStep(s.l, a, ev[k].at + w), maxStep(s.r, a, ev[k].at + w)});
      }
    };
    auto m = std::make_unique<M>();
    prepareModule(*m, rate, p);
    expectEquals(m->activeVoices(), 0, "idle before the notes " + tag);
    const Stereo out = renderNotes(*m, total, block, ev, p);
    expectEquals(m->activeVoices(), 8, "ten notes on eight voices " + tag);
    double window, steady;
    measure(out, window, steady);
    expect(steady > 0.0, "the steady chord sounds " + tag);
    if (block == 8192 && rate == 48000.0 && vel == 127) std::printf("  steal: step around the steals %.5f, steady chord %.5f\n", window, steady);
    expect(window <= steady * (1.0 + eps),
           "steal step " + std::to_string(window) + " > steady chord step " + std::to_string(steady) + " " + tag);
    const Stereo bad = hard(total, ev);
    double hw, hs;
    measure(bad, hw, hs);
    if (block == 8192 && rate == 48000.0 && vel == 127) std::printf("  steal without a fade: step %.5f, steady chord %.5f\n", hw, hs);
    expect(hw > hs * (1.0 + eps), "the check can fail: with no steal fade the step " + std::to_string(hw) +
                                      " must exceed the steady " + std::to_string(hs) + " " + tag);
  }

  // The same timeline at every block size gives the same samples, within float_rel_eps x peak.
  void checkSampleExact(double rate, int vel, const std::string& tag, const typename M::Settings& p) {
    const double eps = gsdftest::threshold(*th, "float_rel_eps");
    std::vector<NoteEvent> ev;
    // Positions off every block edge: +13 and +29 samples keep them clear of multiples of 37 and 8192.
    const size_t o = 13;
    ev.push_back({atSeconds(0.01, rate) + o, gsdf::MidiMessage::noteOn(0, 60, vel)});
    ev.push_back({atSeconds(0.03, rate) + o + 16, gsdf::MidiMessage::noteOn(0, 64, vel)});
    ev.push_back({atSeconds(0.06, rate) + o, gsdf::MidiMessage::noteOn(0, 67, vel)});
    ev.push_back({atSeconds(0.12, rate) + o, gsdf::MidiMessage::noteOff(0, 64)});
    ev.push_back({atSeconds(0.2, rate) + o, gsdf::MidiMessage::pitchBend(0, 12000)});
    ev.push_back({atSeconds(0.25, rate) + o, gsdf::MidiMessage::controlChange(0, 1, 100)});
    const size_t total = atSeconds(0.35, rate);
    Stereo ref;
    double refPeak = 0;
    bool first = true;
    for (double bd : gsdftest::thresholdList(*th, "block_sizes")) {
      auto m = std::make_unique<M>();
      prepareModule(*m, rate, p);
      Stereo s = renderNotes(*m, total, (size_t) bd, ev, p);
      if (first) { ref = s; refPeak = peakOf(ref.l); first = false; expect(refPeak > 0.0, "the timeline sounds " + tag); continue; }
      double worst = 0;
      for (size_t i = 0; i < total; ++i) worst = std::max(worst, (double) std::fabs(s.l[i] - ref.l[i]));
      expect(worst <= eps * refPeak, "block " + std::to_string((int) bd) + " differs from the first block size by " +
                                         std::to_string(worst) + " > " + std::to_string(eps * refPeak) + " " + tag);
    }
  }
};

}  // namespace gsdftest
