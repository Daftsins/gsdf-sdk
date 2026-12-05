// Behaviour of gsdf::SawLadderSynth: voice count, no stuck notes, a steal without a click, sample-exact events,
// pitch bend at its sample, the mod wheel. Every check runs at rates x block sizes x levels, the levels as note
// velocities (note_render.h velocityFor). From the earlier module test synth/v1; its checks of the module's rows
// (ids, ranges, skew, defaults, version) are gone with the module.
#include <gsdf/unit_test.h>

#include <gsdf/instruments.h>

#include "tests/thresholds_read.h"
#include "tests/helpers/note_render.h"

#include <cstdio>
#include <memory>

namespace {
using gsdf::SawLadderSynth;
using namespace gsdftest;

// The ends of the controls it sets, from the Settings doc in <gsdf/instruments.h>: attack and decay 0.001 s
// at the bottom, cutoff 80 Hz at the bottom.
constexpr float kMinAttack = 0.001f, kMinDecay = 0.001f, kMinCutoffHz = 80.0f;

struct SawLadderSynthTests : NoteTests<SawLadderSynth, &SawLadderSynth::Settings::voices, &SawLadderSynth::Settings::release> {
  using Settings = SawLadderSynth::Settings;
  SawLadderSynthTests() : NoteTests("gsdf::SawLadderSynth", "dsp") {}

  // A pitch the zero-crossing estimator can read: a cutoff well under the fundamentals leaves a near sine.
  static Settings plainParams() {
    Settings p;
    p.attack = kMinAttack;
    p.cutoffHz = kMinCutoffHz;  // 80 Hz: every note below is above it
    p.resonance = 0.0f;
    return p;
  }

  void runTest() override {
    const auto rates = gsdftest::thresholdList(*th, "rates_hz"), blocks = gsdftest::thresholdList(*th, "block_sizes"), levels = gsdftest::thresholdList(*th, "levels_dbfs");
    const double eps = gsdftest::threshold(*th, "float_rel_eps");
    expect(SawLadderSynth().latencySamples() == 0, "latency 0");

    for (double rate : rates)
      for (double bd : blocks)
        for (double lv : levels) {
          const size_t block = (size_t) bd;
          const int vel = velocityFor(lv);
          const std::string tag = std::to_string((int) rate) + "/" + std::to_string((int) bd) + "/" + std::to_string((int) lv);
          checkVoiceCount(rate, block, vel, tag);
          checkNoStuck(rate, block, vel, tag);
          {
            Settings p;
            p.attack = kMinAttack;
            p.decay = kMinDecay;  // the chord is steady at once
            p.cutoffHz = 800.0f;  // soft saw edges: one cut voice's step is the largest thing in the render
            p.voices = 8.0f;
            const float gain = gsdf::dbToGain(p.levelDb);
            checkSteal(rate, block, vel, tag, p, [&](size_t n, const std::vector<NoteEvent>& ev) {
              HardSteal<gsdf::detail::SawLadderVoice, 8> h;
              for (int i = 0; i < 8; ++i) {
                auto& v = h.voice(i);
                v.setSampleRate((float) rate);
                v.setTone(p.cutoffHz, p.resonance);
                v.setEnvelope(p.attack, p.decay, p.sustain, p.release);
              }
              return h.render(n, ev, gain);
            });
          }
          checkSampleExact(rate, vel, tag, Settings{});
          checkBend(rate, block, vel, tag);
          checkModWheel(rate, block, vel, tag);
        }
    (void) eps;
  }

  // Pitch bend: notes across the keyboard hold their pitch; a bend to 16383 (+2 st at the default range)
  // moves the held note at its own sample, and nothing before it.
  void checkBend(double rate, size_t block, int vel, const std::string& tag) {
    const double relFloat = gsdftest::threshold(*th, "float_rel_eps");  // the voice's float pitch arithmetic
    const auto p = plainParams();
    for (int note : {57, 69, 81}) {  // 220, 440, 880 Hz
      auto m = std::make_unique<SawLadderSynth>();
      prepareModule(*m, rate, p);
      const double want = 440.0 * std::pow(2.0, (note - 69) / 12.0);
      const size_t n = atSeconds(0.6, rate);
      const Stereo s = renderNotes(*m, n, block, {{0, gsdf::MidiMessage::noteOn(0, note, vel)}}, p);
      const FreqEstimate e = measureFrequency(s.l, atSeconds(0.05, rate), n, rate);
      const double tol = want * (e.relBound + relFloat);
      expect(e.ok && e.cycles >= 100 && std::fabs(e.hz - want) <= tol,
             "note " + std::to_string(note) + " measured " + std::to_string(e.hz) + " Hz, want " + std::to_string(want) + " +-" +
                 std::to_string(tol) + " over " + std::to_string(e.cycles) + " cycles " + tag);
      if (block == 8192 && rate == 48000.0 && vel == 127)
        std::printf("  synth note %d: %.4f Hz (want %.4f, tolerance %.4f, %d cycles)\n", note, e.hz, want, tol, e.cycles);
    }
    const size_t bendAt = atSeconds(0.3, rate) + 5, n = atSeconds(1.0, rate);
    std::vector<NoteEvent> ev = {{0, gsdf::MidiMessage::noteOn(0, 69, vel)}};
    auto plain = std::make_unique<SawLadderSynth>();
    prepareModule(*plain, rate, p);
    const Stereo a = renderNotes(*plain, n, block, ev, p);
    ev.push_back({bendAt, gsdf::MidiMessage::pitchBend(0, 16383)});
    auto bent = std::make_unique<SawLadderSynth>();
    prepareModule(*bent, rate, p);
    const Stereo b = renderNotes(*bent, n, block, ev, p);
    bool same = true;
    for (size_t i = 0; i < bendAt; ++i) same &= a.l[i] == b.l[i] && a.r[i] == b.r[i];
    expect(same, "the output before the bend is bit-identical to a render without it " + tag);
    const double want = 440.0 * std::pow(2.0, 2.0 / 12.0);
    const FreqEstimate e = measureFrequency(b.l, bendAt + atSeconds(0.05, rate), n, rate);
    const double tol = want * (e.relBound + relFloat);
    expect(e.ok && e.cycles >= 100 && std::fabs(e.hz - want) <= tol,
           "bent note measured " + std::to_string(e.hz) + " Hz, want " + std::to_string(want) + " +-" + std::to_string(tol) + " " + tag);
    if (block == 8192 && rate == 48000.0 && vel == 127)
      std::printf("  synth bend +2 st: %.4f Hz (want %.4f, tolerance %.4f, %d cycles)\n", e.hz, want, tol, e.cycles);
  }

  // Mod wheel: CC1 = 127 at sample P. Equal to the no-CC render exactly before P, different within one note
  // period after it.
  void checkModWheel(double rate, size_t block, int vel, const std::string& tag) {
    const Settings p;
    const size_t P = atSeconds(0.2, rate) + 7, n = atSeconds(0.4, rate);
    std::vector<NoteEvent> ev = {{0, gsdf::MidiMessage::noteOn(0, 69, vel)}};  // 440 Hz
    auto m0 = std::make_unique<SawLadderSynth>();
    prepareModule(*m0, rate, p);
    const Stereo a = renderNotes(*m0, n, block, ev, p);
    ev.push_back({P, gsdf::MidiMessage::controlChange(0, 1, 127)});
    auto m1 = std::make_unique<SawLadderSynth>();
    prepareModule(*m1, rate, p);
    const Stereo b = renderNotes(*m1, n, block, ev, p);
    bool same = true;
    for (size_t i = 0; i < P; ++i) same &= a.l[i] == b.l[i] && a.r[i] == b.r[i];
    expect(same, "before the mod wheel the output is exactly the no-CC render " + tag);
    const size_t period = (size_t) std::ceil(rate / 440.0);
    bool differs = false;
    for (size_t i = P; i < P + period && i < n; ++i) differs |= a.l[i] != b.l[i];
    expect(differs, "within one note period after the mod wheel the output differs " + tag);
  }
};
SawLadderSynthTests t;
}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) return 2;
  t.th = std::make_unique<gsdf::JsonValue>(gsdftest::loadThresholds(argv[1]));
  gsdf::UnitTestRunner runner;
  runner.runAllTests();
  return (runner.getTotalFailures() == 0 && runner.getTotalPasses() > 0) ? 0 : 1;
}
