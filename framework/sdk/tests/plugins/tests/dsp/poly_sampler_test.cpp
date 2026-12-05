// Behaviour of gsdf::PolySampler: voice count, no stuck notes, a steal without a click, sample-exact events,
// pitch bend across the keyboard and at its sample, files. Every check runs at rates x block sizes x levels,
// the levels as note velocities (note_render.h velocityFor). From the earlier module test sampler/v1; its checks
// of the module's rows (ids, version) are gone with the module.
#include <gsdf/testing/scratch_dir.h>
#include <gsdf/instruments.h>
#include <gsdf/unit_test.h>
#include <gsdf/wav.h>

#include "tests/thresholds_read.h"
#include "tests/helpers/note_render.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>

namespace {
using gsdf::PolySampler;
using namespace gsdftest;
namespace fs = std::filesystem;

// The bottom of the attack control, from the Settings doc in <gsdf/instruments.h>: attack 0.001 s.
constexpr float kMinAttack = 0.001f;

// A mono sine written as a 32-bit float WAV, `seconds` long at 44.1 kHz (the example's demo rate).
std::string writeSine(const fs::path& dir, const std::string& name, double hz, double seconds) {
  const uint32_t fileRate = 44100;
  std::vector<float> x((size_t) std::llround(seconds * fileRate));
  for (size_t i = 0; i < x.size(); ++i) x[i] = (float) (0.5 * std::sin(2.0 * M_PI * hz * (double) i / fileRate));
  const std::string path = (dir / name).string();
  gsdf::writeWav(path.c_str(), x.data(), x.size(), 1, fileRate);
  return path;
}

struct PolySamplerTests : NoteTests<PolySampler, &PolySampler::Settings::voices, &PolySampler::Settings::release> {
  using Settings = PolySampler::Settings;
  // Notes far under the tone's root (69): slow playback, so the eight-voice steady chord changes slowly
  // and a voice cut off at its peak is the largest step in the render.
  PolySamplerTests() : NoteTests("gsdf::PolySampler", "dsp") { stealNotes = {24, 26, 28, 29, 31, 33, 35, 36, 38, 40}; }

  void runTest() override {
    const auto rates = gsdftest::thresholdList(*th, "rates_hz"), blocks = gsdftest::thresholdList(*th, "block_sizes"), levels = gsdftest::thresholdList(*th, "levels_dbfs");
    expect(PolySampler().latencySamples() == 0, "latency 0");

    const fs::path dir = gsdf::testing::makeScratchDir("gsdftest_poly_sampler_test_");
    fs::create_directories(dir);
    const std::string sine441 = writeSine(dir, "sine441.wav", 441.0, 3.0);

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
            p.voices = 8.0f;
            const float gain = gsdf::dbToGain(p.levelDb);
            // The hard-steal voices play a tone like the built-in one: 6 harmonics at 1/h^2, 441 Hz, looped.
            std::vector<float> tone(52920);
            for (size_t i = 0; i < tone.size(); ++i) {
              double v = 0;
              for (int h = 1; h <= 6; ++h) v += std::sin(2.0 * M_PI * 441.0 * h * (double) i / 44100.0) / (h * h);
              tone[i] = (float) (0.5 * v);
            }
            gsdf::SampleData data;
            data.interleaved = tone.data();
            data.numFrames = tone.size();
            data.sampleRate = 44100.0;
            data.rootNote = 69;
            data.loopStart = 1000;
            data.loopEnd = 3000;
            data.looping = true;
            checkSteal(rate, block, vel, tag, p, [&](size_t n, const std::vector<NoteEvent>& ev) {
              HardSteal<gsdf::detail::PolySamplerVoice, 8> h;
              for (int i = 0; i < 8; ++i) {
                auto& v = h.voice(i);
                v.setSampleRate((float) rate);
                v.setSample(&data);
                v.setEnvelope(p.attack, p.release);
              }
              return h.render(n, ev, gain);
            });
          }
          checkSampleExact(rate, vel, tag, Settings{});
          checkPitch(rate, block, vel, tag, sine441);
          checkFiles(rate, block, vel, tag, dir, sine441);
        }
    std::error_code ec;
    fs::remove_all(dir, ec);
  }

  // One measurement against its expected pitch, tolerance = the estimator's worst case + the float term.
  void expectPitch(const std::vector<float>& x, size_t from, size_t to, double rate, double want, const std::string& what,
                   const std::string& tag, bool print) {
    const double relFloat = gsdftest::threshold(*th, "float_rel_eps");  // the voice's float pitch arithmetic
    const FreqEstimate e = measureFrequency(x, from, to, rate);
    const double tol = want * (e.relBound + relFloat);
    expect(e.ok && e.cycles >= 100 && std::fabs(e.hz - want) <= tol,
           what + " measured " + std::to_string(e.hz) + " Hz, want " + std::to_string(want) + " +-" + std::to_string(tol) +
               " over " + std::to_string(e.cycles) + " cycles " + tag);
    if (print) std::printf("  sampler %s: %.4f Hz (want %.4f, tolerance %.4f, %d cycles)\n", what.c_str(), e.hz, want, tol, e.cycles);
  }

  // A held note 60 plays the file at its own pitch; notes 48 and 72 an octave under and over; a bend to
  // 16383 (+2 st at the default range) moves the held note at its own sample and nothing before it.
  void checkPitch(double rate, size_t block, int vel, const std::string& tag, const std::string& file) {
    const bool print = block == 8192 && rate == 48000.0 && vel == 127;
    const Settings p;
    const double f0 = 441.0;
    for (int note : {48, 60, 72}) {
      auto m = std::make_unique<PolySampler>();
      prepareModule(*m, rate, p);
      expect(m->loadFile(file.c_str()), "the sine loads " + tag);
      const size_t n = atSeconds(0.6, rate);
      const Stereo s = renderNotes(*m, n, block, {{0, gsdf::MidiMessage::noteOn(0, note, vel)}}, p);
      expectPitch(s.l, atSeconds(0.05, rate), n, rate, f0 * std::pow(2.0, (note - 60) / 12.0), "note " + std::to_string(note), tag, print);
    }
    const size_t bendAt = atSeconds(0.5, rate) + 5, n = atSeconds(1.0, rate);
    std::vector<NoteEvent> ev = {{0, gsdf::MidiMessage::noteOn(0, 60, vel)}};
    auto plain = std::make_unique<PolySampler>();
    prepareModule(*plain, rate, p);
    plain->loadFile(file.c_str());
    const Stereo a = renderNotes(*plain, n, block, ev, p);
    ev.push_back({bendAt, gsdf::MidiMessage::pitchBend(0, 16383)});
    auto bent = std::make_unique<PolySampler>();
    prepareModule(*bent, rate, p);
    bent->loadFile(file.c_str());
    const Stereo b = renderNotes(*bent, n, block, ev, p);
    bool same = true;
    for (size_t i = 0; i < bendAt; ++i) same &= a.l[i] == b.l[i] && a.r[i] == b.r[i];
    expect(same, "the output before the bend is bit-identical to a render without it " + tag);
    expectPitch(a.l, atSeconds(0.05, rate), bendAt, rate, f0, "unbent note", tag, false);
    expectPitch(b.l, bendAt + atSeconds(0.05, rate), n, rate, f0 * std::pow(2.0, 2.0 / 12.0), "bent note", tag, print);
  }

  // Files: an unreadable path returns false and changes nothing; a loaded file plays its own pitch; a second
  // load replaces it.
  void checkFiles(double rate, size_t block, int vel, const std::string& tag, const fs::path& dir, const std::string& file441) {
    const Settings p;
    auto m = std::make_unique<PolySampler>();
    prepareModule(*m, rate, p);
    expect(m->filePath().empty(), "built-in tone until given a file " + tag);
    expect(!m->loadFile((dir / "missing.wav").string().c_str()), "a missing file is refused " + tag);
    expect(m->filePath().empty(), "a refused file leaves the path alone " + tag);
    const std::string notAudio = (dir / "notaudio.wav").string();
    std::ofstream(notAudio) << "this is not audio";
    expect(!m->loadFile(notAudio.c_str()), "a file that is not audio is refused " + tag);
    expect(!m->loadFile(nullptr) && !m->loadFile(""), "no path is refused " + tag);
    const auto builtIn = renderNotes(*m, atSeconds(0.1, rate), block, {{0, gsdf::MidiMessage::noteOn(0, 69, vel)}}, p);
    expect(peakOf(builtIn.l) > 0.0, "the built-in tone sounds " + tag);
    m->reset();
    expect(m->loadFile(file441.c_str()) && m->filePath() == file441, "a file loads and is remembered " + tag);
    expect(!m->loadFile((dir / "missing.wav").string().c_str()) && m->filePath() == file441, "a refused file after a load changes nothing " + tag);
    size_t n = atSeconds(0.6, rate);
    Stereo s = renderNotes(*m, n, block, {{0, gsdf::MidiMessage::noteOn(0, 60, vel)}}, p);
    expectPitch(s.l, atSeconds(0.05, rate), n, rate, 441.0, "loaded file", tag, false);
    const std::string file300 = writeSine(dir, "sine300.wav", 300.0, 3.0);
    expect(m->loadFile(file300.c_str()) && m->filePath() == file300, "a second load replaces the first " + tag);
    s = renderNotes(*m, n, block, {{0, gsdf::MidiMessage::noteOn(0, 60, vel)}}, p);
    expectPitch(s.l, atSeconds(0.05, rate), n, rate, 300.0, "second file", tag, false);
    // clearFile(): back to the built-in tone, exactly as a fresh instance plays it.
    m->reset();
    m->clearFile();
    expect(m->filePath().empty(), "clearFile forgets the path " + tag);
    const auto back = renderNotes(*m, atSeconds(0.1, rate), block, {{0, gsdf::MidiMessage::noteOn(0, 69, vel)}}, p);
    expect(back.l == builtIn.l && back.r == builtIn.r, "clearFile plays the built-in tone again " + tag);
  }
};
PolySamplerTests t;
}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) return 2;
  t.th = std::make_unique<gsdf::JsonValue>(gsdftest::loadThresholds(argv[1]));
  gsdf::UnitTestRunner runner;
  runner.runAllTests();
  return (runner.getTotalFailures() == 0 && runner.getTotalPasses() > 0) ? 0 : 1;
}
