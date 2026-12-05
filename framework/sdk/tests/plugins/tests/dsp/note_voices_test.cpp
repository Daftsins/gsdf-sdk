// The shared parts the note players are built on: <gsdf/instruments.h> detail::notevoices (the note bus, the
// level smoother, the steal-fade flush), and the delay line and quality pair the effects use
// (gsdf::IntegerDelayLine, gsdf::QualityPair). From the earlier core-parts test, retargeted: its checks of the
// removed note-voice header are the notevoices ones here.
#include <gsdf/instruments.h>
#include <gsdf/unit_test.h>

#include <gsdf/dsp.h>
#include <gsdf/resample.h>
#include "tests/thresholds_read.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <vector>

namespace {

std::unique_ptr<gsdf::JsonValue> gTh;

// A pure delay of D samples with its own tiny ring: the expected output is known exactly.
template <int D>
struct PureDelay {
  static constexpr int latencySamples() { return D; }
  void prepare(int) { reset(); }
  void reset() { for (auto& c : h_) for (auto& v : c) v = 0.0f; i_[0] = i_[1] = 0; }
  void processChannel(float* io, const float*, int n, int ch) {
    for (int k = 0; k < n; ++k) {
      const float y = h_[ch][i_[ch]];  // written D samples ago
      h_[ch][i_[ch]] = io[k];
      io[k] = y;
      if (++i_[ch] == D) i_[ch] = 0;
    }
  }
  float h_[2][D] = {};
  int i_[2] = {0, 0};
};
using Pair = gsdf::QualityPair<PureDelay<3>, PureDelay<11>>;

template <class F>
void inBlocks(std::vector<float>& l, std::vector<float>& r, size_t block, F&& f) {
  for (size_t p = 0; p < l.size(); p += block) {
    const size_t n = std::min(block, l.size() - p);
    float* ch[2] = {l.data() + p, r.data() + p};
    gsdf::AudioBlock<float> blk(ch, 2, n);
    f(blk, p);
  }
}

struct NoteVoicesTests : gsdf::UnitTest {
  NoteVoicesTests() : UnitTest("note voices and shared parts", "dsp") {}

  void runTest() override {
    const auto blocks = gsdftest::thresholdList(*gTh, "block_sizes");
    const double eps = gsdftest::threshold(*gTh, "float_rel_eps");
    const double rate = 48000.0;

    namespace nv = gsdf::detail::notevoices;
    using Voice = gsdf::detail::SawLadderVoice;
    using Manager = gsdf::VoiceManager<Voice, 4>;
    auto makeManager = [&](Manager& m) {
      for (int i = 0; i < 4; ++i) {
        m.voice(i).kill();
        m.voice(i).setSampleRate((float) rate);
        m.voice(i).setTone(2000.0f, 0.1f);
        m.voice(i).setEnvelope(0.001f, 0.1f, 0.8f, 0.2f);
      }
      m.setSampleRate(rate);
    };

    beginTest("notevoices::applyLevel: unity is untouched, a change is a ramp, the end level is exact at any block size");
    {
      // 20 time constants of the smoother (kLevelSmoothMs) is e^-20 = 2e-9 of the step, below float rounding.
      const size_t N = (size_t) (20.0 * nv::kLevelSmoothMs * 1e-3 * rate) + 1000, changeAt = 1000;
      std::vector<float> in(N);
      for (size_t i = 0; i < N; ++i) in[i] = (float) (0.5 * std::sin(2.0 * M_PI * 440.0 * (double) i / rate));
      const float target = 0.25f;
      std::vector<std::vector<float>> outs;
      for (double bd : blocks) {
        gsdf::Smooth sm;
        sm.setup((float) rate, nv::kLevelSmoothMs);
        sm.snap(1.0f);
        std::vector<float> l = in, r = in;
        // The target changes at sample `changeAt`; blocks are cut there so it lands exactly.
        size_t pos = 0;
        while (pos < N) {
          size_t n = std::min((size_t) bd, N - pos);
          if (pos < changeAt) n = std::min(n, changeAt - pos);
          float* ch[2] = {l.data() + pos, r.data() + pos};
          gsdf::AudioBlock<float> blk(ch, 2, n);
          nv::applyLevel(blk, sm, pos < changeAt ? 1.0f : target);
          pos += n;
        }
        bool unity = true;
        for (size_t i = 0; i < changeAt; ++i) unity &= l[i] == in[i] && r[i] == in[i];
        expect(unity, "level 1 leaves the block untouched, block=" + std::to_string((int) bd));
        // The first samples after the change are on the way, not at the target: the gain is strictly between.
        size_t k = changeAt;
        while (std::fabs(in[k]) < 0.1f) ++k;  // a sample where the gain can be read
        const double g = (double) l[k] / (double) in[k];
        expect(g < 1.0 && g > (double) target, "a level change ramps, gain " + std::to_string(g) + " block=" + std::to_string((int) bd));
        double err = 0;
        for (size_t i = N - 500; i < N; ++i) err = std::max(err, (double) std::fabs(l[i] - target * in[i]));
        // A float one-pole z += (1 - a)(target - z) stops moving once its step is under half an ulp of the target:
        // it rests within halfUlp / (1 - a) of it, a = exp(-1 / (tau rate)). The block's own multiply adds half
        // an ulp more. Measured against that derived bound, not a tolerance.
        const double a = std::exp(-1.0 / (1e-3 * nv::kLevelSmoothMs * rate));
        const double halfUlp = 0.5 * ((double) std::nextafter(target, 1.0f) - (double) target);
        const double bound = 0.5 * (halfUlp / (1.0 - a) + halfUlp);  // input peak 0.5
        expect(err <= bound, "settles at the target, error " + std::to_string(err) + " > " + std::to_string(bound) + " block=" + std::to_string((int) bd));
        outs.push_back(l);
      }
      for (size_t b = 1; b < outs.size(); ++b) {
        double worst = 0;
        for (size_t i = 0; i < N; ++i) worst = std::max(worst, (double) std::fabs(outs[b][i] - outs[0][i]));
        expect(worst <= eps * 0.5, "block " + std::to_string((int) blocks[b]) + " equals the first block size, worst " + std::to_string(worst));
      }
    }

    beginTest("notevoices::flushStealFades: after killing every voice the manager is silent from its first sample");
    {
      auto sounds = [&](bool flush) {
        Manager m;
        makeManager(m);
        for (int i = 0; i < 6; ++i) m.noteOn(48 + 5 * i, 1.0f);  // two steals: fades are pending
        std::vector<float> l(256, 0.0f), r(256, 0.0f);
        m.renderBlock(l.data(), r.data(), 64);                    // the voices and the fades are running
        for (int i = 0; i < 4; ++i) m.voice(i).kill();
        m.allNotesOff();
        if (flush) nv::flushStealFades(m);
        std::fill(l.begin(), l.end(), 0.0f);
        std::fill(r.begin(), r.end(), 0.0f);
        m.renderBlock(l.data(), r.data(), 128);
        double peak = 0;
        for (size_t i = 0; i < 128; ++i) peak = std::max({peak, (double) std::fabs(l[i]), (double) std::fabs(r[i])});
        return peak;
      };
      expect(sounds(true) == 0.0, "flushed: exactly 0.0");
      // The check can fail: without the flush the steal fades still sound.
      expect(sounds(false) > 0.0, "the check can fail: without the flush the fades leave sound");
    }

    beginTest("notevoices::NoteBus: renders exactly what renderVoices renders, with and without notes");
    for (double bd : blocks) {
      Manager a, b;
      makeManager(a);
      makeManager(b);
      nv::NoteBus bus;
      const size_t N = 4096, n = std::min((size_t) bd, N);
      std::vector<float> la(N, 0.0f), ra(N, 0.0f), lb(N, 0.0f), rb(N, 0.0f);
      bool same = true;
      for (size_t pos = 0; pos < N; pos += n) {
        const size_t m = std::min(n, N - pos);
        gsdf::MidiBuffer mb;
        if (pos == 0) {
          mb.addEvent(gsdf::MidiMessage::noteOn(0, 60, 100), (int) std::min<size_t>(3, m - 1));
          mb.addEvent(gsdf::MidiMessage::noteOn(0, 67, 100), (int) std::min<size_t>(5, m - 1));
        }
        float* ca[2] = {la.data() + pos, ra.data() + pos};
        float* cb[2] = {lb.data() + pos, rb.data() + pos};
        gsdf::AudioBlock<float> blkA(ca, 2, m), blkB(cb, 2, m);
        if (pos == 0) bus.render(a, blkA, mb);
        else bus.render(a, blkA);  // the no-notes form
        gsdf::renderVoices(b, blkB, mb);
      }
      for (size_t i = 0; i < N; ++i) same &= la[i] == lb[i] && ra[i] == rb[i];
      expect(same, "NoteBus equals renderVoices, block=" + std::to_string((int) bd));
      double pk = 0;
      for (float v : la) pk = std::max(pk, (double) std::fabs(v));
      expect(pk > 0.0, "the notes sounded, block=" + std::to_string((int) bd));
    }

    beginTest("IntegerDelayLine: impulse lands at exactly d");
    {
      const int capacity = 100;
      for (int d : {0, 1, 37, capacity})
        for (double bd : blocks) {
          gsdf::IntegerDelayLine dl;
          dl.prepare(2, capacity);
          std::vector<float> l(400, 0.0f), r(400, 0.0f);
          l[0] = 1.0f;
          r[5] = 0.5f;
          inBlocks(l, r, (size_t) bd, [&](gsdf::AudioBlock<float>& b, size_t) { dl.process(b, d); });
          bool ok = true;
          for (int i = 0; i < 400; ++i) {
            ok &= l[i] == (i == d ? 1.0f : 0.0f);
            ok &= r[i] == (i == d + 5 ? 0.5f : 0.0f);
          }
          expect(ok, "d=" + std::to_string(d) + " block=" + std::to_string((int) bd));
        }
    }

    beginTest("QualityPair: latency and impulse");
    for (bool off : {false, true}) {
      Pair p;
      gsdf::ProcessSpec spec;
      spec.sampleRate = rate;
      spec.maximumBlockSize = 8192;
      spec.offline = off;
      p.prepare(spec);
      expect(Pair::latencySamples() == 11, "reported latency 11");
      std::vector<float> l(200, 0.0f), r(200, 0.0f);
      l[0] = 1.0f;
      inBlocks(l, r, 37, [&](gsdf::AudioBlock<float>& b, size_t) { p.process(b); });
      bool ok = true;
      for (int i = 0; i < 200; ++i) ok &= l[i] == (i == 11 ? 1.0f : 0.0f);
      expect(ok, std::string("impulse at 11, offline=") + (off ? "1" : "0"));
    }

    beginTest("QualityPair: flip mid-sine equals the uninterrupted render, no jump");
    for (double bd : blocks)
      for (bool startOff : {false, true}) {
        const size_t N = 6000, flipAt = 2000;
        std::vector<float> x(N);
        const double f = gsdftest::threshold(*gTh, "tone_hz"), A = 0.5;
        for (size_t i = 0; i < N; ++i) x[i] = (float) (A * std::sin(2 * M_PI * f * (double) i / rate));
        std::vector<float> l = x, r = x;
        Pair p;
        gsdf::ProcessSpec spec;
        spec.sampleRate = rate;
        spec.maximumBlockSize = 8192;
        spec.offline = startOff;
        p.prepare(spec);
        // Flips land on block edges; split so one lands exactly at flipAt at every block size.
        size_t pos = 0;
        while (pos < N) {
          if (pos == flipAt) p.setOffline(!startOff);
          size_t n = std::min((size_t) bd, N - pos);
          if (pos < flipAt) n = std::min(n, flipAt - pos);
          float* ch[2] = {l.data() + pos, r.data() + pos};
          gsdf::AudioBlock<float> blk(ch, 2, n);
          p.process(blk);
          pos += n;
        }
        double worst = 0, step = 0;
        const double stepBound = 2 * A * std::sin(M_PI * f / rate) * (1 + eps);
        for (size_t i = 11; i < N; ++i) {
          worst = std::max(worst, (double) std::fabs(l[i] - x[i - 11]));
          if (i > 11) step = std::max(step, (double) std::fabs(l[i] - l[i - 1]));
        }
        expect(worst <= eps * A, "flip error " + std::to_string(worst));
        expect(step <= stepBound, "step " + std::to_string(step) + " > bound");
      }
  }
};

NoteVoicesTests noteVoicesTests;

}  // namespace

int main(int argc, char** argv) {
  if (argc < 2) return 2;
  gTh = std::make_unique<gsdf::JsonValue>(gsdftest::loadThresholds(argv[1]));
  gsdf::UnitTestRunner runner;
  runner.runAllTests();
  return (runner.getTotalFailures() == 0 && runner.getTotalPasses() > 0) ? 0 : 1;
}
