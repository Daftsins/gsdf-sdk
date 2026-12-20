// FaderDryWetMix and equalPowerFaderDb (<gsdf/fader_mix.h>): the curve's points exactly, its ends held, a wet path
// silent at 0 %, the dry path delayed to line up with a 28-sample wet chain, and a move of the mix one crossfade of
// lined-up signals (no swell at its end).
#include <gsdf/fader_mix.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <vector>

static int failures = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++failures; } } while (0)

namespace {

// The wet chain of GSDF Test has 28 samples of latency (OversampledTanhSaturator::latencySamples()); here a pure
// 28-sample delay stands in for it, so the dry and wet paths are the same signal once lined up.
constexpr int kWetLatency = 28;

// Runs `x` (stereo identical) through a mix at `mix` % with a pure `chainDelay`-sample delay as the wet chain and
// the dry path compensated for `wetLatency`, in blocks of `block`; returns channel 0.
// From sample `moveAt` on (at the first block starting there or after), the mix is `moveTo` %.
std::vector<float> runMix(const std::vector<float>& x, float mix, int chainDelay, int wetLatency, size_t block,
                          float wetScale = 1.0f, size_t moveAt = (size_t) -1, float moveTo = 0.0f) {
  gsdf::ProcessSpec spec;
  spec.sampleRate = 48000.0;
  spec.maximumBlockSize = 64;
  spec.numChannels = 2;
  gsdf::FaderDryWetMix m;
  m.prepare(spec, mix, wetLatency);
  gsdf::IntegerDelayLine chain;
  chain.prepare(2, chainDelay);
  std::vector<float> l(x), r(x);
  for (size_t pos = 0; pos < x.size(); pos += block) {
    const size_t n = std::min(block, x.size() - pos);
    float* ch[2] = {l.data() + pos, r.data() + pos};
    gsdf::AudioBlock<float> io(ch, 2, n);
    m.setMix(pos >= moveAt ? moveTo : mix);
    gsdf::AudioBlock<float>& wet = m.beginWet(io);
    chain.process(wet, chainDelay);
    if (wetScale != 1.0f) wet.multiplyBy(wetScale);
    m.process(io, wet);
  }
  return l;
}

}  // namespace

int main() {
  using gsdf::equalPowerFaderDb;
  // The points, exactly: 20 log10 cos/sin (pi/2 x mix) rounded to 0.01 dB; -60 the silent end.
  const float mixes[] = {0.0f, 25.0f, 50.0f, 75.0f, 100.0f};
  const float dry[] = {0.0f, -0.69f, -3.01f, -8.34f, -60.0f};
  for (int i = 0; i < 5; ++i) {
    CHECK(equalPowerFaderDb(mixes[i], false) == dry[i]);
    CHECK(equalPowerFaderDb(mixes[i], true) == dry[4 - i]);
  }
  // The rounding is the law's: each point within 0.005 dB of 20 log10 cos (pi/2 x mix).
  for (int i = 0; i < 4; ++i) {
    const double exact = 20.0 * std::log10(std::cos(std::acos(-1.0) / 2.0 * mixes[i] / 100.0));
    CHECK(std::fabs(exact - dry[i]) <= 0.005);
  }
  // Between points: interpolated in double, cast to float.
  CHECK(equalPowerFaderDb(12.5f, false) == (float) (0.0 + 0.5 * (-0.69 - 0.0)));
  CHECK(equalPowerFaderDb(60.0f, true) == (float) (-3.01 + 0.4 * (-0.69 - -3.01)));
  // Ends held.
  CHECK(equalPowerFaderDb(-10.0f, false) == 0.0f && equalPowerFaderDb(-10.0f, true) == -60.0f);
  CHECK(equalPowerFaderDb(150.0f, false) == -60.0f && equalPowerFaderDb(150.0f, true) == 0.0f);

  // A 997 Hz tone (AES17), 2000 samples.
  std::vector<float> x(2000);
  for (size_t i = 0; i < x.size(); ++i) x[i] = (float) (0.5 * std::sin(2.0 * std::acos(-1.0) * 997.0 * (double) i / 48000.0));

  for (size_t block : {(size_t) 1, (size_t) 37, (size_t) 64}) {
    // Wet silent at 0 %: whatever the wet chain does (here x 4), the output is the dry path alone, delayed.
    const std::vector<float> y0 = runMix(x, 0.0f, kWetLatency, kWetLatency, block, 4.0f);
    bool dryOnly = true;
    for (size_t i = 0; i < x.size(); ++i) {
      const float want = i < (size_t) kWetLatency ? 0.0f : x[i - kWetLatency];
      if (y0[i] != want) dryOnly = false;
    }
    CHECK(dryOnly);

    // Mix 50: both faders at -3.01 dB. Compensated, the dry path lines up with the 28-sample wet chain: every
    // sample is exactly 0 + g x[n-28] + g x[n-28].
    const float g = gsdf::dbToGain(-3.01f);
    const std::vector<float> y = runMix(x, 50.0f, kWetLatency, kWetLatency, block);
    bool aligned = true;
    for (size_t i = 0; i < x.size(); ++i) {
      const float d = i < (size_t) kWetLatency ? 0.0f : x[i - kWetLatency] * g;
      if (y[i] != 0.0f + d + d) aligned = false;
    }
    CHECK(aligned);
    // The same check sees a dry path one sample out (compensated for 27): it is not lined up.
    const std::vector<float> off = runMix(x, 50.0f, kWetLatency, kWetLatency - 1, block);
    bool offAligned = true;
    for (size_t i = 0; i < x.size(); ++i) {
      const float d = i < (size_t) kWetLatency ? 0.0f : x[i - kWetLatency] * g;
      if (off[i] != 0.0f + d + d) offAligned = false;
    }
    CHECK(!offAligned);

    // A move, 0 -> 100 % and back, on a wet chain that is the dry signal once lined up: both faders ramp in the
    // same samples (their 10 ms, gsdf::Gain), one down as the other comes up, so every sample is x[n-28] times
    // gains that sum to 1, within float rounding: each gain is accumulated `g += step` over the ramp's 480 samples,
    // at most 2^-24 of a gain of 1 off per addition, two gains, times the 0.5 peak. A dry fade delayed after its
    // fader reaches the output 28 samples late and both paths play near full for that long: up to 28 / 480 of
    // the peak too much at 48 kHz.
    const double kRounding = 2.0 * 480.0 * std::ldexp(1.0, -24) * 0.5;
    for (const float from : {0.0f, 100.0f}) {
      const std::vector<float> moved = runMix(x, from, kWetLatency, kWetLatency, block, 1.0f, 500, 100.0f - from);
      double worst = 0.0;
      for (size_t i = (size_t) kWetLatency; i < x.size(); ++i)
        worst = std::max(worst, std::fabs((double) moved[i] - x[i - kWetLatency]));
      if (!(worst <= kRounding)) std::printf("  move from %.0f %%, block %zu: %.3e off the lined-up input\n", from, block, worst);
      CHECK(worst <= kRounding);
    }
  }

  // The mix adds no latency of its own.
  gsdf::FaderDryWetMix m;
  CHECK(m.latencySamples() == 0);

  std::printf(failures ? "fader_mix: %d FAILED\n" : "fader_mix: all passed\n", failures);
  return failures ? 1 : 0;
}
