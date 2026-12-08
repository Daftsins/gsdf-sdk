// SPDX-License-Identifier: Apache-2.0
// GSDF SDK: a parallel dry/wet mix on two dB faders, the dry path delayed to line up with the wet one.
//
// Mix 0..100 % runs a dry and a wet fader in dB along an equal-power law (equalPowerFaderDb), each fader a
// gsdf::Gain with a true-silence floor (setFaderDecibels) that starts AT its curve value and ramps 10 ms on a
// move. The wet path is the caller's: beginWet() hands out a copy of the input, the caller runs its wet chain on
// it, and process() sums the two after delaying the dry path by the wet chain's latency.
//
// Not DryWetMixer / CompensatedDryWetMixer (dsp.h): those run equal-power GAINS with a 20 ms glide; this runs dB
// faders with the 10 ms ramp of gsdf::Gain, which is what GSDF Test ships. Header-only, no platform headers.
#pragma once

#include <gsdf/dsp.h>
#include <gsdf/shaping.h>

#include <algorithm>
#include <cstddef>
#include <vector>

namespace gsdf {

/** A mix position (0..100 %) as the dB of its dry (`wet` false) or wet fader: the points 0, 25, 50, 75, 100 %
 *  give dry 0, -0.69, -3.01, -8.34, -60 dB and wet the mirror. They are 20 log10 of cos and sin (pi/2 x mix),
 *  rounded to 0.01 dB; -60 is the faders' silent end (setFaderDecibels' floor), standing in for 20 log10 0.
 *  Interpolated in double between the points, cast to float and clamped to -60..12 dB, the gain row
 *  (gsdf::blocks::Gain); beyond the first or last point the end value is held. */
inline float equalPowerFaderDb(float mixPercent, bool wet) {
  struct Point { double x, y; };
  static constexpr Point kDry[] = {{0, 0}, {25, -0.69}, {50, -3.01}, {75, -8.34}, {100, -60}};
  static constexpr Point kWet[] = {{0, -60}, {25, -8.34}, {50, -3.01}, {75, -0.69}, {100, 0}};
  constexpr size_t N = sizeof(kDry) / sizeof(kDry[0]);
  // The gain row's range, -60..12 dB (gsdf::blocks::Gain, kSettings).
  constexpr float kLoDb = -60.0f, kHiDb = 12.0f;
  const Point* pts = wet ? kWet : kDry;
  const double x = mixPercent;
  double v;
  if (x <= pts[0].x) v = pts[0].y;
  else if (x >= pts[N - 1].x) v = pts[N - 1].y;
  else {
    size_t k = 1;
    while (pts[k].x < x) ++k;
    const double t = (x - pts[k - 1].x) / (pts[k].x - pts[k - 1].x);
    v = pts[k - 1].y + t * (pts[k].y - pts[k - 1].y);
  }
  return std::min(std::max((float) v, kLoDb), kHiDb);
}

/** A parallel dry/wet mix on equal-power dB faders, its dry path delayed by the wet chain's latency.
 *  prepare() allocates; the rest is [audio-thread]. Per block: setMix, beginWet, the caller's wet chain on the
 *  block beginWet returned, then process. A block is at most spec.maximumBlockSize samples. */
class FaderDryWetMix {
public:
  /** The faders' silent end, in dB: -60, the bottom of the gain row (equalPowerFaderDb). */
  static constexpr float kFloorDb = -60.0f;

  /** Sizes the wet copy for spec, and the dry delay for `wetLatency` samples (the wet chain's latency). Both
   *  faders start AT the curve's values for `mixPercent`, with no ramp. */
  void prepare(const ProcessSpec& spec, float mixPercent, int wetLatency) {
    nch_ = (int) spec.numChannels;
    maxBlock_ = std::max(1, (int) spec.maximumBlockSize);
    mix_ = mixPercent;
    wetLatency_ = std::max(0, wetLatency);
    dry_.prepare(spec);
    dry_.setFaderDecibels(equalPowerFaderDb(mixPercent, false), kFloorDb);
    dry_.reset();
    wet_.prepare(spec);
    wet_.setFaderDecibels(equalPowerFaderDb(mixPercent, true), kFloorDb);
    wet_.reset();
    delay_.prepare(nch_, wetLatency_);
    buf_.assign((size_t) nch_ * (size_t) maxBlock_, 0.0f);
    ptrs_.assign((size_t) nch_, nullptr);
    for (int c = 0; c < nch_; ++c) ptrs_[(size_t) c] = buf_.data() + (size_t) c * (size_t) maxBlock_;
  }

  /** The mix position, 0..100 %, read by the next process(). */
  void setMix(float mixPercent) { mix_ = mixPercent; }

  /** A copy of `in` (at most the prepared channels, at most maximumBlockSize samples) in this mix's own buffer:
   *  the block the caller's wet chain runs on. Valid until the next beginWet(). */
  AudioBlock<float>& beginWet(const AudioBlock<float>& in) {
    const size_t ch = std::min(in.getNumChannels(), (size_t) nch_);
    const size_t n = std::min(in.getNumSamples(), (size_t) maxBlock_);
    for (size_t c = 0; c < ch; ++c) std::copy(in.getChannelPointer(c), in.getChannelPointer(c) + n, ptrs_[c]);
    wetBlock_ = AudioBlock<float>(ptrs_.data(), ch, n);
    return wetBlock_;
  }

  /** In place: the wet fader on `wet`, the dry path delayed by the wet latency, the dry fader on it, then
   *  io = 0 + dry + wet per sample, in that order. The dry path is delayed BEFORE its fader, so both faders move
   *  on lined-up signals in the same samples: a move is heard as one crossfade whose gains sum as the law says.
   *  Faded first and delayed after, the dry fade reached the output the wet latency later than the wet fade, and
   *  for that long both paths played near full: a 0 -> 100 % move ended with an extra latency / ramp length of the
   *  dry level on top (28 / 441 samples at 44.1 kHz: +0.5 dB on a wet chain as loud as the dry one). A settled fader commutes with
   *  the delay, so a mix that does not move renders bit for bit as before. */
  void process(AudioBlock<float>& io, AudioBlock<float>& wet) {
    wet_.setFaderDecibels(equalPowerFaderDb(mix_, true), kFloorDb);
    wet_.process(wet);
    delay_.process(io, wetLatency_);
    dry_.setFaderDecibels(equalPowerFaderDb(mix_, false), kFloorDb);
    dry_.process(io);
    const size_t ch = std::min(io.getNumChannels(), wet.getNumChannels());
    const size_t n = std::min(io.getNumSamples(), wet.getNumSamples());
    for (size_t c = 0; c < ch; ++c) {
      float* d = io.getChannelPointer(c);
      const float* w = wet.getChannelPointer(c);
      for (size_t i = 0; i < n; ++i) d[i] = 0.0f + d[i] + w[i];
    }
  }

  /** The faders jump to their targets and the dry delay empties. */
  void reset() {
    dry_.reset();
    wet_.reset();
    delay_.reset();
  }

  /** 0: the mix itself adds nothing; a parallel's latency is its wet chain's. */
  int latencySamples() const { return 0; }

private:
  Gain dry_, wet_;
  IntegerDelayLine delay_;
  std::vector<float> buf_;
  std::vector<float*> ptrs_;
  AudioBlock<float> wetBlock_;
  float mix_ = 0.0f;
  int nch_ = 2, maxBlock_ = 128, wetLatency_ = 0;  // until prepare(): ProcessSpec's own defaults
};

}  // namespace gsdf
