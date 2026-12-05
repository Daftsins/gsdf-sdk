// Behaviour of gsdf::Gain (shaping.h, included through dsp.h) as a plain gain in decibels: no latency, 0 dB untouched bit for bit,
// a settled gain is the input times dbToGain within 1 ulp, reset() jumps to the target.
// From the earlier module test gain/v1; its checks of the module's row (id, range, version) are gone with the module.
#include <gsdf/dsp.h>
#include <gsdf/unit_test.h>

#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace {

constexpr size_t kBlock = 64;
constexpr int kSettleBlocks = 32;  // 32 x 64 = 2048 samples, well past the 10 ms ramp (480 at 48 kHz)

// Distance in representable floats between a and b (0 = identical). Both finite and positive here.
int64_t ulpDistance(float a, float b) {
  int32_t ia, ib;
  std::memcpy(&ia, &a, sizeof ia);
  std::memcpy(&ib, &b, sizeof ib);
  return std::llabs((int64_t) ia - (int64_t) ib);
}

struct GainTests : gsdf::UnitTest {
  GainTests() : UnitTest("gsdf::Gain", "dsp") {}

  void runTest() override {
    gsdf::ProcessSpec spec;
    spec.sampleRate = 48000.0;
    spec.maximumBlockSize = kBlock;

    std::vector<float> l(kBlock), r(kBlock), inL(kBlock), inR(kBlock);
    for (size_t i = 0; i < kBlock; ++i) {
      inL[i] = 0.01f * (float) (i + 1);    // a ramp
      inR[i] = -0.013f * (float) (i + 1);  // a different ramp, so a channel swap would show
    }
    auto fill = [&] {
      l = inL;
      r = inR;
    };

    beginTest("latency");
    {
      gsdf::Gain g;
      g.prepare(spec);
      // A Gain adds no delay: it has no latency member at all, so the reference is an impulse that stays put.
      std::vector<float> a(kBlock, 0.0f), b(kBlock, 0.0f);
      a[0] = 1.0f;
      float* ch[2] = {a.data(), b.data()};
      gsdf::AudioBlock<float> blk(ch, 2, kBlock);
      g.setGainDecibels(0.0f);
      g.process(blk);
      expect(a[0] == 1.0f && a[1] == 0.0f, "an impulse stays at sample 0");
    }

    beginTest("0 dB is bit-identical");
    {
      gsdf::Gain g;
      g.prepare(spec);
      g.setGainDecibels(0.0f);
      fill();
      float* ch[2] = {l.data(), r.data()};
      gsdf::AudioBlock<float> blk(ch, 2, kBlock);
      g.process(blk);
      expect(std::memcmp(l.data(), inL.data(), kBlock * sizeof(float)) == 0, "left unchanged");
      expect(std::memcmp(r.data(), inR.data(), kBlock * sizeof(float)) == 0, "right unchanged");
    }

    beginTest("-20 dB settled is input x dbToGain(-20) within 1 ulp");
    {
      gsdf::Gain g;
      g.prepare(spec);
      g.setGainDecibels(-20.0f);
      for (int b = 0; b < kSettleBlocks; ++b) {
        fill();
        float* ch[2] = {l.data(), r.data()};
        gsdf::AudioBlock<float> blk(ch, 2, kBlock);
        g.process(blk);
      }
      fill();
      float* ch[2] = {l.data(), r.data()};
      gsdf::AudioBlock<float> blk(ch, 2, kBlock);
      g.process(blk);
      const float k = gsdf::dbToGain(-20.0f);
      int64_t worst = 0;
      for (size_t i = 0; i < kBlock; ++i) {
        worst = std::max(worst, ulpDistance(l[i], inL[i] * k));
        // right is negative: mirror to positive so the integer distance is valid
        worst = std::max(worst, ulpDistance(-r[i], -(inR[i] * k)));
      }
      // One float multiply rounds to <= 0.5 ulp; 1 ulp leaves room for dbToGain's own last-bit difference.
      expect(worst <= 1, "worst error " + std::to_string(worst) + " ulp");
    }

    beginTest("reset jumps to the target");
    {
      gsdf::Gain g;
      g.prepare(spec);
      g.setGainDecibels(-20.0f);
      fill();
      float* ch[2] = {l.data(), r.data()};
      gsdf::AudioBlock<float> blk(ch, 2, kBlock);
      g.process(blk);  // starts a ramp
      g.reset();       // jumps to the target gain
      fill();
      g.process(blk);
      const float k = gsdf::dbToGain(-20.0f);
      expect(ulpDistance(l[kBlock - 1], inL[kBlock - 1] * k) <= 1, "full gain right after reset");
    }
  }
};

GainTests gainTests;

}  // namespace

int main() {
  gsdf::UnitTestRunner runner;
  runner.runAllTests();
  // A run that checked nothing must not pass.
  return (runner.getTotalFailures() == 0 && runner.getTotalPasses() > 0) ? 0 : 1;
}
