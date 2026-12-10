// GSDF Test's signal flow, composed by hand from the SDK's classes: the reference the plugin tests judge the
// wrapper path against (parameter delivery, the offline flag, the sidechain port, channel layouts).
// Written from the signal-flow description of the plugin (the dry/wet saturator with a ducker) and its numbers,
// NOT from test/plugin.cpp: no code is shared with it, so a mistake in one does not hide in the other.
//
//   input -> delay (latency) ---------------------------------> dry gain -+
//   input -> saturator (drive) -> wet gain -------------------------------+-> sum -> out gain -> ducker -> output
//   sidechain key -> delay (latency) ---------------------------------------------------------^ (listens)
//
// The saturator delays by its latency; the dry path (before its fader) and the key are delayed by the same so they line up.
// Controls, in order: Gain dB (-60..12, default 0), Mix % (0..100, default 0), Drive x (1..20, default 2),
// Duck % (0..100, default 0). Header-only, no platform headers.
#pragma once

#include <gsdf/dsp.h>
#include <gsdf/ducker.h>
#include <gsdf/shaping.h>
#include <gsdf/tanh_saturator.h>

#include <algorithm>
#include <cmath>
#include <vector>

namespace gsdftest {
namespace chain {

// The faders' range, dB: the gain stages' own row (-60 is true silence).
inline constexpr float kFaderMinDb = -60.0f, kFaderMaxDb = 12.0f;
// The ducker's follower times: 5 ms attack, 120 ms release (the plugin's fixed "tuned" values).
inline constexpr float kAttackMs = 5.0f, kReleaseMs = 120.0f;
// The control defaults: gain 0 dB, mix 0 %, drive 2, duck 0 %.
inline constexpr float kDefaults[4] = {0.0f, 0.0f, 2.0f, 0.0f};

// The Mix law: dB of the dry and the wet leg at Mix = 0, 25, 50, 75, 100 %. Equal power: 20 log10 of cos and sin
// of (pi/2 x mix), rounded to 0.01 dB; -60 is the silent end of the faders. Between points: a straight line.
inline constexpr double kMixAt[5] = {0, 25, 50, 75, 100};
inline constexpr double kDryDb[5] = {0, -0.69, -3.01, -8.34, -60};
inline constexpr double kWetDb[5] = {-60, -8.34, -3.01, -0.69, 0};

inline float legDb(double mix, const double (&db)[5]) {
  if (mix <= kMixAt[0]) return (float) db[0];
  if (mix >= kMixAt[4]) return (float) db[4];
  const size_t hi = (size_t) (std::upper_bound(kMixAt, kMixAt + 5, mix) - kMixAt);  // first point beyond mix
  const double f = (mix - kMixAt[hi - 1]) / (kMixAt[hi] - kMixAt[hi - 1]);
  return (float) (db[hi - 1] + f * (db[hi] - db[hi - 1]));
}
inline float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

struct Result {
  std::vector<float> l, r;  // r is silent for one channel
  int latency = 0;
};

/** The chain over whole signals, in blocks of `block`. `channels` 1 or 2 (a mono run reads inL only). `key`: the
 *  sidechain on both key channels, nullptr = nothing routed (silence). `p`: the four controls, held for the whole
 *  render. `withDuck` false: the saturator as it was before the ducker existed (no ducker stage at all). */
inline Result render(double rate, size_t block, unsigned channels, bool offline, const std::vector<float>& inL,
                     const std::vector<float>& inR, const float* p, const std::vector<float>* key, bool withDuck = true) {
  Result res;
  const size_t total = inL.size();
  gsdf::ProcessSpec spec;
  spec.sampleRate = rate;
  spec.maximumBlockSize = (uint32_t) block;
  spec.numChannels = channels;
  spec.offline = offline;
  const int lat = gsdf::OversampledTanhSaturator::latencySamples();
  res.latency = lat;

  gsdf::Gain dry, wet, out;
  gsdf::OversampledTanhSaturator sat;
  gsdf::SidechainDucker duck;
  gsdf::IntegerDelayLine dryDelay, keyDelay;
  const int keyCh = 2;
  // Every stage starts where the control defaults put it, then the controls move it (a 10 ms ramp).
  dry.prepare(spec);
  dry.setFaderDecibels(legDb(kDefaults[1], kDryDb), kFaderMinDb);
  dry.reset();
  wet.prepare(spec);
  wet.setFaderDecibels(legDb(kDefaults[1], kWetDb), kFaderMinDb);
  wet.reset();
  out.prepare(spec);
  sat.prepare(spec);
  sat.setOffline(offline);
  duck.prepare(spec, {kDefaults[3], kAttackMs, kReleaseMs});
  dryDelay.prepare((int) channels, lat);
  keyDelay.prepare(keyCh, lat);

  res.l = inL;
  res.r = channels > 1 ? inR : std::vector<float>(total, 0.0f);
  std::vector<float> wl(block), wr(block), kl(block), kr(block);
  for (size_t pos = 0; pos < total; pos += block) {
    const size_t n = std::min(block, total - pos);
    float* io[2] = {res.l.data() + pos, res.r.data() + pos};
    float* wp[2] = {wl.data(), wr.data()};
    float* kp[2] = {kl.data(), kr.data()};
    gsdf::AudioBlock<float> x(io, channels, n);
    for (unsigned c = 0; c < channels; ++c) std::copy(io[c], io[c] + n, wp[c]);
    gsdf::AudioBlock<float> w(wp, channels, n);

    // Saturated leg.
    sat.setDrive(clampf(p[2], 1.0f, 20.0f));
    sat.process(w);
    wet.setFaderDecibels(legDb(p[1], kWetDb), kFaderMinDb);
    wet.process(w);
    // Clean leg, delayed to meet it, then its fader: both faders move on lined-up signals (the SDK's fader mix
    // delays the dry path before its fader since 7335a66, so a Mix move is one crossfade).
    dryDelay.process(x, lat);
    dry.setFaderDecibels(legDb(p[1], kDryDb), kFaderMinDb);
    dry.process(x);
    // The legs meet, then the output gain.
    for (unsigned c = 0; c < channels; ++c)
      for (size_t i = 0; i < n; ++i) io[c][i] = io[c][i] + wp[c][i];
    out.setGainDecibels(clampf(p[0], kFaderMinDb, kFaderMaxDb));
    out.process(x);

    if (withDuck) {
      for (int c = 0; c < keyCh; ++c) {
        if (key) std::copy(key->begin() + (long) pos, key->begin() + (long) (pos + n), kp[c]);
        else std::fill(kp[c], kp[c] + n, 0.0f);
      }
      gsdf::AudioBlock<float> k(kp, (size_t) keyCh, n);
      keyDelay.process(k, lat);
      duck.set({clampf(p[3], 0.0f, 100.0f), kAttackMs, kReleaseMs});
      duck.process(x, k);
    }
  }
  return res;
}

}  // namespace chain
}  // namespace gsdftest
