// SPDX-License-Identifier: Apache-2.0
// GSDF SDK: a sidechain ducker as a class: the louder the key, the further the signal is pushed down.
//
// The ducker of examples/ducker, without the plugin around it: a peak follower on the key
// (EnvFollower), an amount smoothed over 12 ms, and the gain 1 - amount * envelope * 4.
#pragma once

#include <gsdf/dsp.h>

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace gsdf {

/** Pushes a signal down by what a key signal does. [audio-thread] for process() and reset(). */
class SidechainDucker {
public:
  /** The three controls. Defaults are the rows of examples/ducker/plugin.cpp (kParamTable):
   *  amount 0..100 %, attack 0.1..100 ms, release 10..1000 ms. */
  struct Settings {
    float amountPercent = 60.0f;
    float attackMs = 5.0f;
    float releaseMs = 120.0f;
  };

  /** Prepares at the defaults of Settings. An overload, not a default argument: a nested struct's member
   *  initialisers cannot be used in a default argument inside its own enclosing class. */
  void prepare(const ProcessSpec& spec) { prepare(spec, Settings{}); }

  /** Sizes the follower and the amount smoother for the rate and starts AT `start`. The example
   *  snaps its amount to 1.0 (a percentage control would read 100 %), which would duck the first
   *  12 ms of a keyed signal; here it begins where it is told. */
  void prepare(const ProcessSpec& spec, const Settings& start) {
    const float sr = (float) spec.sampleRate;
    env_.setSampleRate(sr);
    // 12 ms: the example's amount smoother (examples/ducker/plugin.cpp, duckSm.setup).
    amount_.setup(sr, 12.0f);
    amount_.snap(start.amountPercent * 0.01f);
    env_.setTimes(start.attackMs, start.releaseMs);
    env_.reset();
    lastAttack_ = start.attackMs;
    lastRelease_ = start.releaseMs;
    settings_ = start;
  }

  /** The envelope falls to rest; the amount stays where it is. */
  void reset() {
    env_.reset();
    amount_.snap(amount_.value());
  }

  /** Stores the values the next process() reads. No work is done until then. */
  void set(const Settings& s) { settings_ = s; }

  /** No key plugged in: a silent one. */
  void process(AudioBlock<float>& io) {
    const AudioBlock<float> none(nullptr, 0, io.getNumSamples());
    run(io, none);
  }

  /** Ducks `io` in place by `key` (its louder channel, per sample). */
  void process(AudioBlock<float>& io, const AudioBlock<float>& key) { run(io, key); }

  /** The ducker adds no delay. */
  int latencySamples() const { return 0; }

private:
  void run(AudioBlock<float>& io, const AudioBlock<float>& key) {
    const Settings& p = settings_;
    // Follower times are controls; rebuilt only when one moved (two exp() per rebuild).
    if (p.attackMs != lastAttack_ || p.releaseMs != lastRelease_) {
      env_.setTimes(p.attackMs, p.releaseMs);
      lastAttack_ = p.attackMs;
      lastRelease_ = p.releaseMs;
    }
    const size_t n = io.getNumSamples();
    const size_t nch = io.getNumChannels();
    const size_t kch = n > 0 && key.getNumSamples() >= n ? key.getNumChannels() : 0;
    const float target = p.amountPercent * 0.01f;  // a percentage
    for (size_t i = 0; i < n; ++i) {
      const float amount = amount_.next(target);
      // The key is the larger |key| across its channels.
      float k = 0.0f;
      for (size_t c = 0; c < kch; ++c) k = std::max(k, std::fabs(key.getChannelPointer(c)[i]));
      // The example's law: env is a peak follower in 0..~1 for sane material, so x4 reaches full
      // duck at a quarter-scale key; clamped so a hot key cannot invert the signal.
      const float duck = std::max(0.0f, 1.0f - amount * env_.process(k) * 4.0f);
      for (size_t c = 0; c < nch; ++c) io.getChannelPointer(c)[i] *= duck;
    }
  }

  EnvFollower env_;
  Smooth amount_;
  Settings settings_;
  float lastAttack_ = -1.0f, lastRelease_ = -1.0f;
};

}  // namespace gsdf
